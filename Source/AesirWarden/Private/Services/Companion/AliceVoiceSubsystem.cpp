// Copyright (c) 2026 YYchainsAw. All rights reserved.
#include "Services/Companion/AliceVoiceSubsystem.h"

#include "Async/Async.h"
#include "Audio.h"
#include "Interfaces/IHttpRequest.h"
#include "Combat/AesirCombatFeedbackSubsystem.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/AesirCombatPrototypePlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Services/Companion/CompanionChatSubsystem.h"
#include "Services/Companion/CompanionCombatSubsystem.h"
#include "Settings/AesirGameUserSettings.h"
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

constexpr double BurstTapSeconds = .22;

#if PLATFORM_WINDOWS
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
static bool IsSmokeTest()
{
	return FApp::IsUnattended() && FParse::Param(FCommandLine::Get(), TEXT("AliceVoiceSmoke")) &&
		!FPlatformMisc::GetEnvironmentVariable(TEXT("AESIR_NPC_SAVE_ID")).IsEmpty();
}
#endif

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
	StopWatchingRequest();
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
	if (Mode == EInput::ChatPanel) return PC->IsCompanionChatOpen() && Panel.IsValid() && Panel->IsVisible();
	if (PC->IsCompanionChatOpen() || PC->IsMoveInputIgnored()) return false;
	if (Mode == EInput::Gameplay) return true;
	auto* Battle = World->GetGameInstance()->GetSubsystem<UCompanionCombatSubsystem>();
	return Battle && Battle->CanShowPoiseBurst();
}

void UAliceVoiceSubsystem::Tick(float Delta)
{
	if (BurstPressedAt >= 0. && FPlatformTime::Seconds() - BurstPressedAt >= AliceVoice::BurstTapSeconds)
	{
		BurstPressedAt = -1.;
		StartCapture(EInput::Gameplay, nullptr);
	}
	if (auto* Chat = PendingChat.Get(); Chat && !Chat->HasPendingMessage()) StopWatchingRequest();
	if (!Capture && !bBusy) return;
	if (!IsCurrent() || !AliceVoice::InputEnabled()) { Cancel(); return; }
	if (Capture && FPlatformTime::Seconds() - Started >= 12.)
	{
		Cancel();
		Notice(TEXT("录音已超时，请重试"));
	}
}

void UAliceVoiceSubsystem::Notice(const FString& Text)
{
	Message = Text;
	Until = FPlatformTime::Seconds() + 3.;
	if (Mode != EInput::ChatPanel)
		if (auto* Feedback = GetWorld()->GetSubsystem<UAesirCombatFeedbackSubsystem>())
			Feedback->OnAliceSpeech.Broadcast(FText::FromString(Text), Capture ? 12.f : 2.6f);
}

FString UAliceVoiceSubsystem::DialogueStatus() const
{
	if (Mode != EInput::ChatPanel) return {};
	if (Capture) return TEXT("正在听  ·  松开 V 云端识别");
	if (bBusy) return TEXT("正在识别…");
	return FPlatformTime::Seconds() < Until ? Message : FString();
}

void UAliceVoiceSubsystem::Begin(EInput Input, UAesirCompanionChatWidget* Dialogue)
{
	if (!bActive) return;
	if (Input == EInput::Gameplay)
	{
		const auto* PC = Cast<AAesirCombatPrototypePlayerController>(GetWorld()->GetFirstPlayerController());
		auto* Combat = GetWorld()->GetGameInstance()->GetSubsystem<UCompanionCombatSubsystem>();
		if (PC && PC->GetCompanionPoiseBurstKey() == EKeys::V && Combat && Combat->CanShowPoiseBurst())
		{
			// Delay microphone access until a shared V press becomes a hold.
			if (!AliceVoice::InputEnabled()) Combat->TogglePoiseBurst();
			else BurstPressedAt = FPlatformTime::Seconds();
			return;
		}
	}
	StartCapture(Input, Dialogue);
}

void UAliceVoiceSubsystem::StartCapture(EInput Input, UAesirCompanionChatWidget* Dialogue)
{
	if (Capture || bBusy) return;
	Mode = Input;
	Panel = Dialogue;
	if (!IsCurrent()) return;
	if (!AliceVoice::InputEnabled()) { Notice(TEXT("按键说话已关闭")); return; }
	auto* Chat = GetWorld()->GetGameInstance()->GetSubsystem<UCompanionChatSubsystem>();
	if (!Chat || Chat->GetSelectedCompanionId() != TEXT("companion.alice")) return;
	if (Mode != EInput::BattleOrder && Chat->HasPendingMessage())
	{
		Notice(Chat->HasUnconfirmedMessage() ? TEXT("打开对话框重试或取消上一条消息") : TEXT("请等上一条回复"));
		return;
	}
#if PLATFORM_WINDOWS
	if (Mode != EInput::BattleOrder) Chat->PrepareCombatSession();
	auto NewCapture = MakeShared<FAliceCapture>();
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
	if (AliceVoice::IsSmokeTest())
	{
		NewCapture->Device.Samples = AliceWindows::Synthesize(L"艾莉，你今天怎么样");
	}
	else
#endif
	{
		if (FSlateApplication::IsInitialized() && !FSlateApplication::Get().IsActive()) return;
		if (!NewCapture->Device.Open()) { Notice(TEXT("请检查麦克风和权限")); return; }
	}
	++Turn;
	Started = FPlatformTime::Seconds();
	Capture = MoveTemp(NewCapture);
	Notice(Mode == EInput::BattleOrder ? TEXT("正在听  ·  松开 B 指挥") : TEXT("正在听  ·  松开 V 云端识别"));
#else
	Notice(TEXT("请使用文字对话"));
#endif
}

void UAliceVoiceSubsystem::Release(EInput Input)
{
	if (Input == EInput::Gameplay && BurstPressedAt >= 0.)
	{
		const double Held = FPlatformTime::Seconds() - BurstPressedAt;
		BurstPressedAt = -1.;
		if (Held < AliceVoice::BurstTapSeconds)
		{
			if (auto* Combat = GetWorld()->GetGameInstance()->GetSubsystem<UCompanionCombatSubsystem>())
				Combat->TogglePoiseBurst();
		}
		return;
	}
	if (!Capture || Input != Mode) return;
	if (!IsCurrent() || !AliceVoice::InputEnabled()) { Cancel(); return; }
#if PLATFORM_WINDOWS
	Capture->Device.Close();
	auto Audio = MoveTemp(Capture->Device.Samples);
	Capture.Reset();
	if (Audio.size() < AliceWindows::Rate / 5) { Notice(TEXT("请按住说话")); return; }
	// Do not spend a cloud turn on a muted device. Keep the threshold low for quiet microphones.
	if (Input != EInput::BattleOrder && !AliceWindows::HasSignal(Audio, 32))
	{
		Notice(TEXT("没有听到声音，请检查麦克风"));
		return;
	}
	bBusy = true;
	Notice(TEXT("正在识别…"));
	TWeakObjectPtr<UAliceVoiceSubsystem> Weak(this);
	if (Mode != EInput::BattleOrder)
	{
		auto* Chat = GetWorld()->GetGameInstance()->GetSubsystem<UCompanionChatSubsystem>();
		TArray<uint8> Wave;
		SerializeWaveFile(Wave, reinterpret_cast<const uint8*>(Audio.data()),
			static_cast<int32>(Audio.size() * sizeof(short)), 1, AliceWindows::Rate);
		if (Chat)
			VoiceRequest = Chat->CreateVoiceRequest(Wave, [Weak, Id = Turn](const FString& Line, const FString& Error)
			{
				if (auto* Self = Weak.Get(); Self && Self->Turn == Id && Self->bBusy)
				{
					Self->VoiceRequest.Reset();
					Self->Transcribed(Line, Error);
				}
			});
		const FHttpRequestPtr Request = VoiceRequest;
		if (!Request) Transcribed({}, TEXT("艾莉尚未连接，请稍后再试"));
		else if (!Request->ProcessRequest() && VoiceRequest == Request)
		{
			Request->OnProcessRequestComplete().Unbind();
			VoiceRequest.Reset();
			Transcribed({}, TEXT("语音发送失败，请检查网络"));
		}
		return;
	}
	Async(EAsyncExecution::ThreadPool, [Weak, Audio = MoveTemp(Audio), Id = Turn]() mutable
	{
		const auto Result = AliceWindows::Recognize(MoveTemp(Audio), AliceVoice::Commands());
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
	if (Mode == EInput::BattleOrder)
	{
		auto* Combat = GetWorld()->GetGameInstance()->GetSubsystem<UCompanionCombatSubsystem>();
		Notice(Combat->IssueVoiceOrder(Text));
		return;
	}
	if (Mode == EInput::ChatPanel)
	{
		Panel->SubmitVoice(Text);
		return;
	}

	const FString Line = NormalizeDialogue(Text);
	if (Line.IsEmpty()) { Notice(TEXT("没听清，请再说一次")); return; }
	auto* Chat = GetWorld()->GetGameInstance()->GetSubsystem<UCompanionChatSubsystem>();
	if (!Chat || Chat->GetSelectedCompanionId() != TEXT("companion.alice")) return;
	if (Chat->HasPendingMessage()) { Notice(TEXT("请等上一条回复")); return; }

#if PLATFORM_WINDOWS && WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
	if (AliceVoice::IsSmokeTest()) UE_LOG(LogTemp, Display, TEXT("ALICE_CLOUD_TRANSCRIBED chars=%d"), Line.Len());
#endif
	// The HUD already receives replies. Listen for failures before dispatch, including synchronous rejection.
	PendingChat = Chat;
	Chat->OnRequestFailed.AddUniqueDynamic(this, &ThisClass::HandleVoiceFailure);
	Notice(TEXT("等待艾莉回复…"));
	if (!Chat->SendChatMessage(Line) && PendingChat.IsValid())
		HandleVoiceFailure(TEXT("消息未发送，请稍后重试"));
}

FString UAliceVoiceSubsystem::NormalizeDialogue(const FString& Text)
{
	FString Line = Text.TrimStartAndEnd();
	if (Line.StartsWith(TEXT("/"))) return {};
	if (Line.StartsWith(TEXT("艾里")) || Line.StartsWith(TEXT("艾丽"))) Line = TEXT("艾莉") + Line.Mid(2);
	return Line;
}

void UAliceVoiceSubsystem::HandleVoiceFailure(const FString& Error)
{
	StopWatchingRequest();
	if (auto* Feedback = GetWorld()->GetSubsystem<UAesirCombatFeedbackSubsystem>())
		Feedback->OnAliceSpeech.Broadcast(FText::FromString(Error), 4.f);
}

void UAliceVoiceSubsystem::StopWatchingRequest()
{
	if (auto* Chat = PendingChat.Get())
		Chat->OnRequestFailed.RemoveDynamic(this, &ThisClass::HandleVoiceFailure);
	PendingChat.Reset();
}

void UAliceVoiceSubsystem::Cancel()
{
	++Turn;
	BurstPressedAt = -1.;
	// A session reset can precede OnRequestFailed in the same dispatch. Keep watching
	// the submitted request until the chat queue drains or reports its error.
	const bool bInterrupted = Capture || bBusy;
	if (VoiceRequest)
	{
		VoiceRequest->OnProcessRequestComplete().Unbind();
		VoiceRequest->CancelRequest();
		VoiceRequest.Reset();
	}
	Capture.Reset();
	bBusy = false;
	if (bInterrupted && bActive && Mode != EInput::ChatPanel)
		Notice(Mode == EInput::BattleOrder ? TEXT("指挥已取消") : TEXT("语音已取消"));
	Until = 0.;
	Panel.Reset();
}

#if PLATFORM_WINDOWS && WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "HAL/IConsoleManager.h"
#include "InputKeyEventArgs.h"
#include "Blueprint/WidgetBlueprintLibrary.h"
#include "Engine/GameInstance.h"

#include "UI/AesirCombatHUDWidget.h"
#include "Components/TextBlock.h"

// Run through the real gameplay key bindings with synthetic input and an isolated save.
static FAutoConsoleCommandWithWorld AliceVoiceSmokeCommand(
	TEXT("Aesir.Companion.VoiceSmoke"), TEXT("Run a hands-free Chinese voice turn in an isolated game session."),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
	{
		if (!World || !World->IsGameWorld() || !AliceVoice::IsSmokeTest()) return;
		const TWeakObjectPtr<UWorld> WeakWorld(World);
		const double Start = FPlatformTime::Seconds();
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda(
			[WeakWorld, Start, PressedAt = -1., Released = false, Pages = 0, Remaining = FString(), LastPage = FString()](float) mutable
			{
				const double Now = FPlatformTime::Seconds();
				UWorld* Game = WeakWorld.Get();
				auto* PC = Game ? Cast<AAesirCombatPrototypePlayerController>(Game->GetFirstPlayerController()) : nullptr;
				if (!Game || Now - Start > 55. || (PC && PC->IsCompanionChatOpen()))
				{
					UE_LOG(LogTemp, Error, TEXT("ALICE_VOICE_FAILED pressed=%d released=%d"), PressedAt >= 0., Released);
					FPlatformMisc::RequestExitWithStatus(false, 1);
					return false;
				}
				auto* Chat = Game->GetGameInstance()->GetSubsystem<UCompanionChatSubsystem>();
				auto* Voice = Game->GetSubsystem<UAliceVoiceSubsystem>();
				if (!PC || !Chat || !Voice || !PC->GetPawn() || PC->IsMoveInputIgnored()) return true;
				if (PressedAt < 0.)
				{
					if (Now - Start < 2.) return true;
					Chat->LastPlayerReplyForTest.Reset();
					PC->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::V, IE_Pressed, 1.f));
					PressedAt = Now;
					return true;
				}
				if (!Released)
				{
					if (!Voice->IsListening() || Now - PressedAt < .5) return true;
					PC->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::V, IE_Released, 0));
					Released = true;
					UE_LOG(LogTemp, Display, TEXT("ALICE_VOICE_RELEASED panel=0"));
					return true;
				}
				if (Voice->IsListening() || Chat->HasPendingMessage() || Now - PressedAt < 1.) return true;
				TArray<UUserWidget*> HUDs;
				UWidgetBlueprintLibrary::GetAllWidgetsOfClass(Game, HUDs, UAesirCombatHUDWidget::StaticClass(), true);
				const auto* Line = HUDs.Num() == 1 ? Cast<UTextBlock>(HUDs[0]->GetWidgetFromName(TEXT("Txt_AliceLine"))) : nullptr;
				if (!Line || !Line->IsVisible() || Line->GetText().IsEmpty()) return true;
				const FString Caption = Line->GetText().ToString();
				// The HUD paginates long replies at natural pauses. Require every page in order.
				if (Chat->LastPlayerReplyForTest.IsEmpty() || Caption == LastPage) return true;
				if (Pages == 0)
					Remaining = Chat->LastPlayerReplyForTest.Replace(TEXT("\r"), TEXT(" ")).Replace(TEXT("\n"), TEXT(" ")).TrimStartAndEnd();
				if (!Remaining.RemoveFromStart(Caption, ESearchCase::CaseSensitive)) return true;
				LastPage = Caption;
				Remaining.TrimStartInline();
				++Pages;
				if (!Remaining.IsEmpty()) return true;
				UE_LOG(LogTemp, Display, TEXT("ALICE_VOICE_CAPTION panel=0 chars=%d pages=%d"), Chat->LastPlayerReplyForTest.Len(), Pages);
				FPlatformMisc::RequestExitWithStatus(false, 0);
				return false;
			}), .1f);
	}));

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAliceSpeechRoundTrip, "Aesir.Companion.Voice.MandarinRoundTrip",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAliceSpeechRoundTrip::RunTest(const FString&)
{
	using namespace AliceWindows;
	const auto Grammar = AliceVoice::Commands();
	TestTrue(TEXT("Empty capture is ignored"), Recognize({}, {}).Result == EResult::Unclear);
	TestFalse(TEXT("Muted devices do not upload"), HasSignal(FAudio(Rate), 32));
	TestTrue(TEXT("Silence cannot trigger a command"), Recognize(FAudio(Rate), Grammar).Result == EResult::Unclear);
	const auto Sample = Synthesize(L"艾莉，你今天怎么样");
	if (Sample.empty()) { AddWarning(TEXT("Chinese SAPI voice missing. Skipping speech round trip.")); return true; }
	TestTrue(TEXT("Chinese voice produces PCM"), Sample.size() > Rate / 2);
	TArray<uint8> Wave;
	SerializeWaveFile(Wave, reinterpret_cast<const uint8*>(Sample.data()), static_cast<int32>(Sample.size() * 2), 1, Rate);
	TestEqual(TEXT("PCM16 WAV length"), Wave.Num(), 44 + static_cast<int32>(Sample.size() * 2));
	if (Recognize(Sample, Grammar).Result == EResult::Missing) { AddWarning(TEXT("Chinese SAPI recognizer missing.")); return true; }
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
