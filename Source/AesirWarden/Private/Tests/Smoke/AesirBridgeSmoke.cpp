// Copyright (c) 2026 YYchainsAw. All rights reserved.

#if !UE_BUILD_SHIPPING && WITH_DEV_AUTOMATION_TESTS

#include "AesirWarden.h"
#include "AI/Companion/AesirCompanionAIController.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Components/SkeletalMeshComponent.h"
#include "Blueprint/WidgetBlueprintLibrary.h"
#include "Components/TextBlock.h"
#include "Components/ScrollBox.h"
#include "Components/VerticalBox.h"
#include "UI/AesirCompanionChatWidget.h"
#include "Characters/Companion/AesirCompanionCharacter.h"
#include "Combat/AesirHealthComponent.h"
#include "Combat/AesirCombatFeedbackSubsystem.h"
#include "Camera/CameraActor.h"
#include "InputKeyEventArgs.h"
#include "Misc/CommandLine.h"
#include "Services/Companion/CompanionRecoverySubsystem.h"
#include "Services/Companion/CompanionChatSubsystem.h"
#include "Components/Button.h"
#include "Components/CapsuleComponent.h"
#include "Components/WorldPartitionStreamingSourceComponent.h"
#include "Containers/Ticker.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "Framework/AesirCombatPrototypePlayerController.h"
#include "Framework/Flow/AesirCombatTutorial.h"
#include "Framework/Flow/AesirEncounterReset.h"
#include "Framework/Flow/AesirLevelFlowDirector.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "UI/AesirCombatResultWidget.h"
#include "UObject/Package.h"

namespace AesirBridgeSmoke
{
struct FRun
{
	enum class EStep { Start, Stream, Follow, Caption, OpenChat, Talk, Close, Resume, Fall, Retry };
	EStep Step = EStep::Start;
	TWeakObjectPtr<UGameInstance> Game;
	TWeakObjectPtr<UWorld> Initial;
	TWeakObjectPtr<UWorldPartitionStreamingSourceComponent> Source;
	double Deadline = FPlatformTime::Seconds() + 320.;
	double TalkAt = 0.;
	double StartedFollow = 0.;
	FVector LastAlice = FVector::ZeroVector;
	// Explicit opt-in only. This submits real text to the configured companion service.
	const bool bLiveChat = FParse::Param(FCommandLine::Get(), TEXT("AesirLiveChatProbe"));
	const bool bCheckFace = bLiveChat && FParse::Param(FCommandLine::Get(), TEXT("AesirFaceProbe"));
	// Preserve the quick, chat-only probe. Opt into a map reload to check the
	// recovery path with the same live chat, camera and input state.
	const bool bRetryAfterChat = FParse::Param(FCommandLine::Get(), TEXT("AesirBridgeRetryProbe"));
	const bool bCheckRecovery = FParse::Param(FCommandLine::Get(), TEXT("AesirRecoveryProbe"));
	CompanionScoped::FBinding BeforeDeath;
	FString SaveGeneration;
	double RecoveryDeadline = 0.;
	int32 Sent = 0;
	double SentAt = 0.;
	double ReplyAt = 0.;
	bool bCapturedReply = false;
	int32 Frame = 0;
	double LastFrameTime = -1.;
	FString DialogueClip;
	TArray<FVector> Neutral;
	double PeakMotion = 0.;

	// Sample local transforms after the AnimBP has evaluated the mesh. Moving the
	// head or turning toward the player cannot cause a false positive here.
	bool SampleFace(USkeletalMeshComponent* Mesh, bool bBaseline)
	{
		const auto Bones = Mesh->GetBoneSpaceTransformsView();
		int32 Index = 0;
		for (const TCHAR* Name : {TEXT("C_brow_mid"), TEXT("L_brow_mid"), TEXT("L_lip_corner"),
			TEXT("R_lip_corner"), TEXT("L_eye_lid_upper_mid")})
		{
			const int32 Bone = Mesh->GetBoneIndex(Name);
			if (!Bones.IsValidIndex(Bone)) return false;
			const FVector Position = Bones[Bone].GetTranslation();
			if (bBaseline) Neutral.Add(Position);
			else PeakMotion = FMath::Max(PeakMotion, FVector::Distance(Position, Neutral[Index]));
			++Index;
		}
		return true;
	}

	const TCHAR* CheckExpression(AAesirCompanionCharacter* Alice, double Now, bool& bComplete)
	{
		bComplete = false;
		auto* Mesh = Alice->GetMesh();
		auto* Anim = Mesh->GetAnimInstance();
		auto* Montage = Anim ? Anim->GetCurrentActiveMontage() : nullptr;
		auto* Clip = Montage ? Montage->GetFirstAnimReference() : nullptr;
		if (Clip && Clip->GetOutermost()->GetName().StartsWith(TEXT("/Game/Aesir/Animations/Companions/Alice/Sparrow/Dialogue/")))
		{
			DialogueClip = Clip->GetName();
			if (!SampleFace(Mesh, false)) return TEXT("face bones missing during reply");
			return Now - ReplyAt < 6. ? nullptr : TEXT("dialogue montage did not end");
		}
		if (DialogueClip.IsEmpty())
			return Now - ReplyAt < 3. ? nullptr : TEXT("no expression sequence for reply");
		if (PeakMotion < .05) return TEXT("no evaluated face movement");
		bComplete = true;
		UE_LOG(LogAesirWarden, Display, TEXT("ALICE_FACE_REPLY: turn=%d clip=%s peak_cm=%.4f frame=%d"),
			Sent, *DialogueClip, PeakMotion, Frame);
		return nullptr;
	}

	bool CheckChat(UWorld* World, AAesirCompanionCharacter* Alice)
	{
		TArray<UUserWidget*> Widgets;
		UWidgetBlueprintLibrary::GetAllWidgetsOfClass(World, Widgets, UAesirCompanionChatWidget::StaticClass(), true);
		auto* Panel = Widgets.Num() == 1 ? Widgets[0] : nullptr;
		auto* Input = Panel ? Cast<UEditableTextBox>(Panel->GetWidgetFromName(TEXT("ChatInput"))) : nullptr;
		auto* Transcript = Panel ? Cast<UScrollBox>(Panel->GetWidgetFromName(TEXT("TranscriptScroll"))) : nullptr;
		auto* AI = Cast<AAesirCompanionAIController>(Alice->GetController());
		if (!Input || !Transcript || !AI) return Finish(TEXT("missing chat controls or Alice controller"));
		const double Now = FPlatformTime::Seconds();
		if (bCheckFace && World->GetTimeSeconds() - LastFrameTime >= 1. / 30. - 0.001)
		{
			LastFrameTime = World->GetTimeSeconds();
			UE_LOG(LogAesirWarden, Verbose, TEXT("ALICE_FACE_FRAME: index=%d seconds=%.5f"), Frame, LastFrameTime);
			FScreenshotRequest::RequestScreenshot(FString::Printf(TEXT("AliceFace%04d"), Frame++), true, false);
		}
		if (!Sent && !SentAt)
		{
			if (!bCheckFace) FScreenshotRequest::RequestScreenshot(TEXT("AliceOpening"), true, false);
			SentAt = Now;
			return true;
		}
		if (Sent)
		{
			auto* Row = Cast<UVerticalBox>(Transcript->GetChildAt(Transcript->GetChildrenCount() - 1));
			auto* Speaker = Row ? Cast<UTextBlock>(Row->GetChildAt(0)) : nullptr;
			auto* Body = Row ? Cast<UTextBlock>(Row->GetChildAt(1)) : nullptr;
			if (!Speaker || !Body || Body->GetText().IsEmpty()) return Finish(TEXT("missing dialogue line"));
			if (Speaker->GetText().ToString() == TEXT("提示")) return Finish(TEXT("chat reported a service error"));
			if (Speaker->GetText().ToString() != TEXT("艾莉"))
				return Now - SentAt < 25. ? true : Finish(TEXT("no reply appeared in chat"));
		}
		if (Sent > 0)
		{
			// Screenshot encoding can stall the game thread. Montage playback
			// advances in simulation time, while the network deadline uses wall time.
			const double PlaybackTime = bCheckFace ? World->GetTimeSeconds() : Now;
			if (ReplyAt == 0.) ReplyAt = PlaybackTime;
			if (bCheckFace)
			{
				bool bComplete = false;
				if (const TCHAR* Failure = CheckExpression(Alice, PlaybackTime, bComplete)) return Finish(Failure);
				if (!bComplete) return true;
			}
			if (PlaybackTime - ReplyAt < .35) return true;
			if (!bCheckFace && Sent == 1 && !bCapturedReply)
			{
				FScreenshotRequest::RequestScreenshot(TEXT("AliceDialogue"), true, false);
				bCapturedReply = true;
				return true;
			}
			ReplyAt = 0.;
		}
		if (!bCheckFace && Sent == 2 && !AI->IsWaitingForPlayerCommand()) return Finish(TEXT("wait not applied"));
		if (Sent == 3)
		{
			if (!bCheckFace)
			{
				if (!AI->IsFollowingPlayerCommand()) return Finish(TEXT("follow not applied"));
				FScreenshotRequest::RequestScreenshot(TEXT("AliceOnline"), true, false);
			}
			Step = EStep::Resume;
			TalkAt = World->GetTimeSeconds() - StartedFollow - 1.5;
			return true;
		}
		const TCHAR* Messages[] = {TEXT("我们走到哪儿了？接下来要小心什么？"), TEXT("艾莉，原地等待"), TEXT("艾莉，跟随我")};
		const TCHAR* FaceMessages[] = {TEXT("这座桥看起来好高，过桥时你最担心什么？"),
			TEXT("艾莉，其实你笑起来特别好看。"), TEXT("等我们平安回来，一起去看极光吧！你期待吗？")};
		if (bCheckFace)
		{
			Neutral.Reset();
			DialogueClip.Reset();
			PeakMotion = 0.;
			if (!SampleFace(Alice->GetMesh(), true)) return Finish(TEXT("missing neutral face bones"));
		}
		const FText Message = FText::FromString(bCheckFace ? FaceMessages[Sent] : Messages[Sent]);
		++Sent;
		SentAt = Now;
		Input->SetText(Message);
		Input->OnTextCommitted.Broadcast(Message, ETextCommit::OnEnter);
		return Input->GetText().IsEmpty() ? true : Finish(TEXT("message was rejected"));
	}

	bool Finish(const TCHAR* Failure = nullptr) const
	{
		if (Failure)
		{
			UE_LOG(LogAesirWarden, Error, TEXT("BRIDGE_SMOKE_FAIL: step=%d %s"), int32(Step), Failure);
		}
		else if (bCheckFace)
		{
			UE_LOG(LogAesirWarden, Display, TEXT("ALICE_FACE_SMOKE_PASS: replies=%d frames=%d"), Sent, Frame);
		}
		else if (bLiveChat)
		{
			UE_LOG(LogAesirWarden, Display, TEXT("COMPANION_CHAT_SMOKE_PASS: replies=3 wait=1 follow=1 controls=1"));
		}
		if (!Failure && Step == EStep::Retry)
		{
			UE_LOG(LogAesirWarden, Display, TEXT("BRIDGE_SMOKE_PASS: catch_up=1 fall=1 checkpoint=1"));
		}
		FPlatformMisc::RequestExitWithStatus(false, Failure ? 1 : 0);
		return false;
	}

	// Find an empty shaft alongside the bridge and let gravity cross the lethal plane.
	static bool StartFall(ACharacter& Player)
	{
		const FCollisionQueryParams Params(SCENE_QUERY_STAT(AesirBridgeSmoke), false, &Player);
		for (double X : {10200., 9400., 11100., 12000.})
		for (double Y : {3650., 1050., 4300., 350.})
		{
			const FVector Start(X, Y, 1450.);
			if (Player.GetWorld()->SweepTestByChannel(Start, FVector(X, Y, 250.), FQuat::Identity,
				ECC_Pawn, Player.GetCapsuleComponent()->GetCollisionShape(), Params)) continue;
			if (!Player.TeleportTo(Start, Player.GetActorRotation())) continue;
			Player.GetCharacterMovement()->StopMovementImmediately();
			Player.GetCharacterMovement()->SetMovementMode(MOVE_Falling);
			return true;
		}
		return false;
	}

	bool Tick()
	{
		if (bCheckRecovery && (!bLiveChat || !bRetryAfterChat || bCheckFace))
			return Finish(TEXT("recovery probe requires live chat and bridge retry without face capture"));
		if (FPlatformTime::Seconds() > Deadline) return Finish(TEXT("timeout"));
		UWorld* World = Game.IsValid() ? Game->GetWorld() : nullptr;
		if (!World || !World->HasBegunPlay() || (Step == EStep::Retry && World == Initial.Get())) return true;
		auto* Mode = World->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
		auto* PC = Cast<AAesirCombatPrototypePlayerController>(World->GetFirstPlayerController());
		auto* Player = PC ? Cast<ACharacter>(PC->GetPawn()) : nullptr;
		TActorIterator<AAesirLevelFlowDirector> Flow(World);
		TActorIterator<AAesirCombatTutorial> Lesson(World);
		if (!Mode || !PC || !Player || !Flow || !Lesson) return true;
		const auto Phase = Flow->GetFlowState();
		if (Phase == EAesirLevelFlowState::Uninitialized) return true;
		const auto* Health = Player->FindComponentByClass<UAesirHealthComponent>();
		if (!Health) return Finish(TEXT("no player health"));
		if (Step == EStep::Retry)
		{
			const FVector Position = Player->GetActorLocation();
			if (Phase != EAesirLevelFlowState::Exploration || !Lesson->IsComplete() || PC->IsMoveInputIgnored() ||
				PC->IsLookInputIgnored() || PC->IsCompanionChatOpen() ||
				Health->IsDead() || Mode->GetMatchResult() != EAesirMatchResult::None ||
				FVector::Dist(Position, FVector(7390,405,2640)) > 170.)
				return Finish(TEXT("retry did not restore control and completed lesson at the bridge"));
			if (bCheckRecovery)
			{
				// Travel finishes before the HTTP discovery, bind and recovery requests.
				const double Now = FPlatformTime::Seconds();
				if (RecoveryDeadline == 0.) RecoveryDeadline = Now + 20.;
				CompanionScoped::FBinding After;
				FString Generation;
				const auto* Recovery = Game->GetSubsystem<UCompanionRecoverySubsystem>();
				if (!Recovery || !Recovery->ReadRecoveryForTest(After, Generation) || After.RunId == BeforeDeath.RunId)
					return Now < RecoveryDeadline ? true : Finish(TEXT("no fresh recovery session after bridge retry"));
				if (After.RunBindingId == BeforeDeath.RunBindingId || Generation != SaveGeneration ||
					After.GameId != BeforeDeath.GameId || After.PlayerId != BeforeDeath.PlayerId ||
					After.SaveId != BeforeDeath.SaveId || After.CompanionId != BeforeDeath.CompanionId ||
					After.MemoryEpoch != BeforeDeath.MemoryEpoch)
					return Finish(TEXT("bridge retry reused binding or changed recovery identity"));
				const auto* Chat = Game->GetSubsystem<UCompanionChatSubsystem>();
				if (!Chat || !Chat->HasConfirmedHeartbeatForTest(After.RunId))
					return Now < RecoveryDeadline ? true : Finish(TEXT("no confirmed heartbeat on the new run"));
				UE_LOG(LogAesirWarden, Display, TEXT("BRIDGE_RECOVERY_PASS: fresh_run=1 fresh_binding=1 same_owner=1 same_save=1 same_epoch=1 heartbeat=1"));
			}
			return Finish();
		}
		if (Step == EStep::Fall)
		{
			if (Mode->GetMatchResult() == EAesirMatchResult::None) return true;
			if (!Health->IsDead() || !Mode->CanRetryBridge() || Mode->CanRetryBoss() || Mode->CanRetryTutorial() ||
				Player->GetActorLocation().Z > 600.) return Finish(TEXT("wrong death or retry type"));
			auto* Widget = PC->GetCombatResultWidget();
			if (!Widget || !Widget->IsInViewport() || !Widget->IsDefeatReady()) return true;
			auto* Retry = Cast<UButton>(Widget->GetWidgetFromName(TEXT("BTN_Restart")));
			if (!Retry || !Retry->IsVisible() || !Retry->GetIsEnabled()) return Finish(TEXT("retry unavailable"));
			Step = EStep::Retry;
			Retry->OnClicked.Broadcast();
			return true;
		}
		if (Step == EStep::Start)
		{
			if (Phase == EAesirLevelFlowState::MainMenu) { Flow->RequestStartGame(); return true; }
			if (Phase == EAesirLevelFlowState::OpeningCinematic) { Flow->SkipOpeningCinematic(); return true; }
			if (Phase != EAesirLevelFlowState::Exploration || Health->IsDead()) return Finish(TEXT("campfire unsafe"));
			auto* Stream = NewObject<UWorldPartitionStreamingSourceComponent>(*Lesson, NAME_None, RF_Transient);
			Stream->RegisterComponent();
			Stream->EnableStreamingSource();
			Source = Stream;
			Step = EStep::Stream;
			return true;
		}
		AAesirCompanionCharacter* Alice = nullptr;
		for (TActorIterator<AAesirCompanionCharacter> It(World); It; ++It)
			if (It->GetCompanionId() == TEXT("companion.alice")) { Alice = *It; break; }
		if (!Alice || Phase != EAesirLevelFlowState::Exploration || Health->IsDead())
			return Finish(TEXT("lost living exploration party"));
		if (Step == EStep::Stream)
		{
			if (!Source.IsValid() || !Source->IsStreamingCompleted() || !Lesson->IsReadyForRetry()) return true;
			Lesson->RestoreCompletedLesson();
			LastAlice = Alice->GetActorLocation();
			if (!AesirEncounter::MoveToBridge(*Player) || FVector::Dist(Player->GetActorLocation(), LastAlice) < 5000.)
				return Finish(TEXT("could not stage separation at bridge"));
			Step = EStep::Follow;
			StartedFollow = World->GetTimeSeconds();
			return true;
		}
		const double Age = World->GetTimeSeconds() - StartedFollow;
		const FVector Here = Alice->GetActorLocation();
		const FVector Offset = Here - Player->GetActorLocation();
		if (Step == EStep::Caption)
		{
			if (Age - TalkAt < .45) return true;
			FScreenshotRequest::RequestScreenshot(TEXT("AliceCaption"), true, false);
			Step = EStep::OpenChat;
			return true;
		}
		if (Step == EStep::OpenChat)
		{
			if (Age - TalkAt < .65) return true;
			FScreenshotRequest::RequestScreenshot(TEXT("AliceSwitch"), true, false);
			TalkAt = Age;
			PC->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::E, IE_Pressed, 1.f));
			Step = EStep::Talk;
			return true;
		}
		if (Step == EStep::Talk)
		{
			PC->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::E, IE_Released, 0));
			Step = EStep::Close;
			return true;
		}
		if (Step == EStep::Close)
		{
			if (Age - TalkAt < 1.6) return true;
			const auto* Camera = Cast<ACameraActor>(PC->GetViewTarget());
			if (!PC->IsCompanionChatOpen() || !PC->IsMoveInputIgnored() || !Camera ||
				FVector::DotProduct(Camera->GetActorForwardVector(), (Here + FVector(0,0,56) - Camera->GetActorLocation()).GetSafeNormal()) < .92)
				return Finish(TEXT("nearby E did not frame Alice and open the chat"));
			if (bLiveChat) return CheckChat(World, Alice);
			FScreenshotRequest::RequestScreenshot(TEXT("ChatNearAlice"), true, false);
			Step = EStep::Resume;
			return true;
		}
		if (Step == EStep::Resume)
		{
			if (Age - TalkAt < 1.95) return true;
			if (PC->IsCompanionChatOpen()) { PC->CloseCompanionChat(); return true; }
			if (Age - TalkAt < 2.55) return true;
			if (PC->GetViewTarget() != Player || PC->IsMoveInputIgnored() || PC->IsLookInputIgnored())
				return Finish(TEXT("chat did not restore camera and controls"));
			if (bCheckRecovery)
			{
				const auto* Recovery = Game->GetSubsystem<UCompanionRecoverySubsystem>();
				if (!Recovery || !Recovery->ReadRecoveryForTest(BeforeDeath, SaveGeneration))
					return Finish(TEXT("recovery state unavailable before bridge death"));
			}
			UE_LOG(LogAesirWarden, Display, TEXT("BRIDGE_CHAT_PASS: near=1 camera=1 controls=1"));
			if (bLiveChat && !bRetryAfterChat) return Finish();
			if (!StartFall(*Player)) return Finish(TEXT("no clear fall beside bridge"));
			Step = EStep::Fall;
			return true;
		}
		if (FVector::Dist(Here, LastAlice) < 1500.)
		{
			LastAlice = Here;
			return Age < 10. ? true : Finish(TEXT("no catch-up teleport"));
		}
		UE_LOG(LogAesirWarden, Display, TEXT("BRIDGE_SMOKE_FOLLOW: age=%.2f offset=%s"), Age, *Offset.ToCompactString());
		if (Age < 1.95 || FMath::Abs(Offset.Size2D()-300.) > 70. || FMath::Abs(Offset.Z) > 180. ||
			FVector::DotProduct(Player->GetActorForwardVector(), Offset.GetSafeNormal2D()) > -.5)
			return Finish(TEXT("unexpected catch-up timing or landing"));
		if (bLiveChat || FParse::Param(FCommandLine::Get(), TEXT("AesirChatProbe")))
		{
			if (FParse::Param(FCommandLine::Get(), TEXT("AesirCaptionProbe")))
			{
				auto* Feedback = World->GetSubsystem<UAesirCombatFeedbackSubsystem>();
				if (!Feedback) return Finish(TEXT("speech event source missing"));
				Feedback->OnAliceSpeech.Broadcast(NSLOCTEXT("AesirRoute", "AliceBridge", "穿过洞口就是石桥，我跟着你。"), 2.f);
				TalkAt = Age;
				Step = EStep::Caption;
				return true;
			}
			TalkAt = Age;
			PC->InputKey(FInputKeyEventArgs(nullptr, INPUTDEVICEID_NONE, EKeys::E, IE_Pressed, 1.f));
			Step = EStep::Talk;
			return true;
		}
		if (!StartFall(*Player)) return Finish(TEXT("no clear fall beside bridge"));
		Step = EStep::Fall;
		return true;
	}
};

FAutoConsoleCommandWithWorld Command(TEXT("Aesir.Bridge.Smoke"),
	TEXT("Run in standalone Main to verify Alice catch-up, physical bridge death and retry. ")
	TEXT("Add -AesirChatProbe for local chat, or -AesirLiveChatProbe to submit real messages. ")
	TEXT("With live chat, add -AesirBridgeRetryProbe to continue through bridge death and retry. ")
	TEXT("Add -AesirRecoveryProbe as well to require persistent recovery across the reload."),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
	{
		if (GIsEditor || !World || World->WorldType != EWorldType::Game ||
			World->GetOutermost()->GetName() != TEXT("/Game/Main"))
		{
			UE_LOG(LogAesirWarden, Error, TEXT("BRIDGE_SMOKE_FAIL: requires /Game/Main -game"));
			if (!GIsEditor) FPlatformMisc::RequestExitWithStatus(false, 1);
			return;
		}
		auto Run = MakeShared<FRun>();
		Run->Initial = World;
		Run->Game = World->GetGameInstance();
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Run](float) { return Run->Tick(); }));
	}));
}
#endif
