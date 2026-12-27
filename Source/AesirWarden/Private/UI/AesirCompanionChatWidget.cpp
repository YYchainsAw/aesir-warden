#include "UI/AesirCompanionChatWidget.h"

#include "AesirWarden.h"
#include "Services/Companion/AliceVoiceSubsystem.h"
#include "Settings/AesirGameUserSettings.h"

#include "Blueprint/WidgetTree.h"
#include "UI/AesirDialoguePanel.h"
#include "Components/SizeBox.h"
#include "Brushes/SlateNoResource.h"
#include "Brushes/SlateColorBrush.h"
#include "Engine/Font.h"
#include "Components/Button.h"
#include "Components/Border.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/ScrollBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Framework/AesirCombatPrototypePlayerController.h"
#include "Input/Reply.h"
#include "InputCoreTypes.h"
#include "Services/Companion/CompanionChatSubsystem.h"
#include "Services/Companion/CompanionRecoverySubsystem.h"

namespace AesirDialogue
{
const FLinearColor Gold(1.f,.74f,.33f);
const FLinearColor Ivory(.91f,.88f,.78f);
const FLinearColor Muted(.60f,.65f,.65f);

FSlateFontInfo Font(UFont* Face, int32 Size)
{
	FSlateFontInfo Info(Face, Size, TEXT("Regular"));
	Info.LetterSpacing = 18;
	Info.OutlineSettings.OutlineSize = 1;
	Info.OutlineSettings.OutlineColor = FLinearColor(.005f,.009f,.012f,.48f);
	return Info;
}
}

namespace
{
FText ChatDisplayName(const FString& Id)
{
	return Id == TEXT("companion.alice") ? NSLOCTEXT("CompanionChat", "Alice", "艾莉") : FText::FromString(Id);
}
}

void UAesirCompanionChatWidget::NativeOnInitialized()
{
	Super::NativeOnInitialized();
	SetIsFocusable(true);
	if (WidgetTree && !WidgetTree->RootWidget)
	{
		BuildFallbackPanel();
	}
	if (ChatInput)
	{
		ChatInput->OnTextCommitted.AddUniqueDynamic(this, &UAesirCompanionChatWidget::HandleTextCommitted);
	}
}

void UAesirCompanionChatWidget::BuildFallbackPanel()
{
	using namespace AesirDialogue;
	auto* Panel = WidgetTree->ConstructWidget<UAesirDialoguePanel>(UAesirDialoguePanel::StaticClass(), TEXT("AliceDialogue"));
	WidgetTree->RootWidget = Panel;
	auto Row = [&](float Height)
	{
		auto* Size = WidgetTree->ConstructWidget<USizeBox>();
		Size->SetHeightOverride(Height);
		Panel->AddChildToVerticalBox(Size);
		auto* Canvas = WidgetTree->ConstructWidget<UCanvasPanel>();
		Size->SetContent(Canvas);
		return Canvas;
	};
	auto* Canvas = Row(46.f);
	MenuFont = LoadObject<UFont>(nullptr, TEXT("/Game/Aesir/UI/Fonts/F_MenuSerif.F_MenuSerif"), nullptr, LOAD_NoWarn);
	if (!MenuFont) MenuFont = LoadObject<UFont>(nullptr, TEXT("/Engine/EngineFonts/Roboto.Roboto"));
	auto Place = [&Canvas](UWidget* Control, float X, float Y, float Width, float Height)
	{
		auto* Slot = Canvas->AddChildToCanvas(Control);
		Slot->SetPosition(FVector2D(X,Y));
		Slot->SetSize(FVector2D(Width,Height));
	};
	auto Label = [this](const FText& Text, int32 Size, FLinearColor Tint, FName Name = NAME_None)
	{
		auto* Item = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), Name);
		Item->SetText(Text);
		Item->SetFont(Font(MenuFont, Size));
		Item->SetColorAndOpacity(FSlateColor(Tint));
		Item->SetShadowOffset(FVector2D(1,1));
		Item->SetShadowColorAndOpacity(FLinearColor::Black);
		return Item;
	};
	auto Action = [&](FName Name, FText Text, int32 Size, bool bPrimary = false)
	{
		auto* Button = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(), Name);
		FButtonStyle Style;
		Style.Normal = FSlateNoResource();
		Style.Disabled = FSlateNoResource();
		Style.Hovered = FSlateColorBrush(FLinearColor(.85f,.57f,.21f,.15f));
		Style.Pressed = FSlateColorBrush(FLinearColor(.85f,.57f,.21f,.29f));
		Style.NormalForeground = FSlateColor(bPrimary ? Gold : Ivory);
		Style.HoveredForeground = FSlateColor(Gold);
		Style.PressedForeground = FSlateColor(FLinearColor::White);
		Style.NormalPadding = FMargin(6,3);
		Style.PressedPadding = FMargin(6,5,6,1);
		Button->SetStyle(Style);
		auto* Title = Label(Text, Size, Ivory);
		Title->SetColorAndOpacity(FSlateColor::UseForeground());
		Button->SetContent(Title);
		return Button;
	};
	CompanionName = Label(FText::GetEmpty(), 22, Gold, TEXT("CompanionName"));
	Place(CompanionName,0,2,96,42);
	ConnectionLabel = Label(FText::GetEmpty(), 17, Muted, TEXT("ConnectionLabel"));
	Place(ConnectionLabel,95,7,267,36);
	auto* Close = Action(TEXT("CloseChat"), NSLOCTEXT("CompanionChat","CloseDialogue","离开   Esc"),18);
	Close->OnClicked.AddUniqueDynamic(this, &ThisClass::RequestClose);
	Place(Close,388,0,136,42);

	TranscriptScroll = WidgetTree->ConstructWidget<UScrollBox>(UScrollBox::StaticClass(), TEXT("TranscriptScroll"));
	FScrollBarStyle Bar = TranscriptScroll->GetWidgetBarStyle();
	Bar.SetNormalThumbImage(FSlateColorBrush(FLinearColor(.88f,.57f,.22f,.48f)));
	Bar.SetHoveredThumbImage(FSlateColorBrush(Gold));
	Bar.SetDraggedThumbImage(FSlateColorBrush(Ivory));
	TranscriptScroll->SetWidgetBarStyle(Bar);
	FScrollBoxStyle Scroll = TranscriptScroll->GetWidgetStyle();
	Scroll.SetTopShadowBrush(FSlateNoResource()).SetBottomShadowBrush(FSlateNoResource());
	TranscriptScroll->SetWidgetStyle(Scroll);
	TranscriptScroll->SetScrollbarThickness(FVector2D(2,2));
	auto* History = WidgetTree->ConstructWidget<USizeBox>();
	History->SetMaxDesiredHeight(230.f);
	History->SetContent(TranscriptScroll);
	Panel->AddChildToVerticalBox(History);
	Canvas = Row(55.f);
	auto* Divider = WidgetTree->ConstructWidget<UBorder>();
	Divider->SetBrushColor(FLinearColor(.96f,.69f,.32f,.26f));
	Place(Divider,0,0,524,1.f);

	ChatInput = WidgetTree->ConstructWidget<UEditableTextBox>(UEditableTextBox::StaticClass(), TEXT("ChatInput"));
	ChatInput->SetHintText(NSLOCTEXT("CompanionChat", "Compose", "对艾莉说…"));
	FEditableTextBoxStyle InputStyle = ChatInput->GetWidgetStyle();
	InputStyle.BackgroundImageNormal = InputStyle.BackgroundImageHovered =
		InputStyle.BackgroundImageFocused = FSlateNoResource();
	InputStyle.SetForegroundColor(FSlateColor(Ivory));
	InputStyle.SetFocusedForegroundColor(FSlateColor(Ivory));
	InputStyle.TextStyle.SetFont(Font(MenuFont, 20));
	InputStyle.TextStyle.SetShadowOffset(FVector2D(1,1));
	InputStyle.TextStyle.SetShadowColorAndOpacity(FLinearColor::Black);
	InputStyle.TextStyle.SetColorAndOpacity(FSlateColor(Ivory));
	InputStyle.SetPadding(FMargin(6,4));
	ChatInput->SetWidgetStyle(InputStyle);
	ChatInput->SetClearKeyboardFocusOnCommit(false);
	Place(ChatInput,0,5,426,50);
	auto* Send = Action(TEXT("SendChat"), NSLOCTEXT("CompanionChat","Send","发送"),21,true);
	Send->OnClicked.AddUniqueDynamic(this, &ThisClass::SendMessage);
	Place(Send,430,5,94,50);

	auto* Recovery = WidgetTree->ConstructWidget<UHorizontalBox>();
	Panel->AddChildToVerticalBox(Recovery);
	RetryButton = Action(TEXT("RetryChat"),NSLOCTEXT("CompanionChat","Retry","重试上一条"),18);
	CancelButton = Action(TEXT("CancelChat"),NSLOCTEXT("CompanionChat","Cancel","取消请求"),18);
	SynchronizationRetry = Action(TEXT("SynchronizationRetry"),NSLOCTEXT("CompanionChat","RetrySynchronization","重试同步"),18);
	RetryButton->OnClicked.AddUniqueDynamic(this, &ThisClass::RetryMessage);
	CancelButton->OnClicked.AddUniqueDynamic(this, &ThisClass::CancelMessage);
	SynchronizationRetry->OnClicked.AddUniqueDynamic(this, &ThisClass::RetrySynchronization);
	for (auto* Button : {RetryButton.Get(), CancelButton.Get(), SynchronizationRetry.Get()})
	{
		Button->SetVisibility(ESlateVisibility::Collapsed);
		Recovery->AddChildToHorizontalBox(Button)->SetPadding(FMargin(0,0,10,0));
	}
	RecoveryStatus = Label(FText::GetEmpty(), 17, Gold, TEXT("RecoveryStatus"));
	RecoveryStatus->SetAutoWrapText(true);
	RecoveryStatus->SetVisibility(ESlateVisibility::Collapsed);
	Panel->AddChildToVerticalBox(RecoveryStatus);
}

void UAesirCompanionChatWidget::ActivateChat()
{
	DeactivateChat();
	if (UGameInstance* Instance = GetGameInstance())
	{
		BoundChat = Instance->GetSubsystem<UCompanionChatSubsystem>();
		BoundRecovery = Instance->GetSubsystem<UCompanionRecoverySubsystem>();
	}
	if (UCompanionChatSubsystem* Chat = BoundChat.Get())
	{
		Chat->OnReplyReceived.AddUniqueDynamic(this, &UAesirCompanionChatWidget::HandleReply);
		Chat->OnRequestFailed.AddUniqueDynamic(this, &UAesirCompanionChatWidget::HandleFailure);
		Chat->OnConversationReset.AddUniqueDynamic(this, &UAesirCompanionChatWidget::ResetConversation);
		Chat->OnCombatHandoffStarted.AddUniqueDynamic(this, &UAesirCompanionChatWidget::HandleCombatHandoff);
	}
	ResetConversation();
	if (UCompanionRecoverySubsystem* Recovery = BoundRecovery.Get())
	{
		Recovery->OnStatusChanged.AddUniqueDynamic(this, &UAesirCompanionChatWidget::UpdateRecoveryStatus);
	}
	UpdateRecoveryStatus();
	FocusChatInput();
}

bool UAesirCompanionChatWidget::BeginVoice()
{
	const auto* Settings = UAesirGameUserSettings::Get();
	if (!ChatInput || !BoundChat.IsValid() || !ChatInput->GetText().IsEmpty() ||
		(Settings && !Settings->IsVoiceInputEnabled())) return false;
	if (auto* Voice = GetWorld()->GetSubsystem<UAliceVoiceSubsystem>())
	{
		ChatInput->SetIsReadOnly(true);
		Voice->Begin(this);
		return true;
	}
	return false;
}

void UAesirCompanionChatWidget::EndVoice()
{
	if (ChatInput) ChatInput->SetIsReadOnly(false);
	if (auto* Voice = GetWorld()->GetSubsystem<UAliceVoiceSubsystem>()) Voice->Release();
}

void UAesirCompanionChatWidget::SubmitVoice(const FString& Text)
{
	if (!ChatInput || !ChatInput->GetText().IsEmpty() || !IsVisible() || Text.TrimStart().StartsWith(TEXT("/"))) return;
	FString Line = Text.TrimStartAndEnd();
	if (Line.StartsWith(TEXT("艾里")) || Line.StartsWith(TEXT("艾丽"))) Line = TEXT("艾莉") + Line.Mid(2);
	ChatInput->SetText(FText::FromString(Line));
	SubmitMessage(Line, TEXT("voice"));
}

void UAesirCompanionChatWidget::DeactivateChat()
{
	if (ChatInput) ChatInput->SetIsReadOnly(false);
	if (BoundChat.IsValid() && GetWorld())
		if (auto* Voice = GetWorld()->GetSubsystem<UAliceVoiceSubsystem>()) Voice->Cancel();
	if (UCompanionRecoverySubsystem* Recovery = BoundRecovery.Get())
	{
		Recovery->OnStatusChanged.RemoveDynamic(this, &UAesirCompanionChatWidget::UpdateRecoveryStatus);
	}
	BoundRecovery.Reset();
	if (UCompanionChatSubsystem* Chat = BoundChat.Get())
	{
		Chat->OnReplyReceived.RemoveDynamic(this, &UAesirCompanionChatWidget::HandleReply);
		Chat->OnRequestFailed.RemoveDynamic(this, &UAesirCompanionChatWidget::HandleFailure);
		Chat->OnConversationReset.RemoveDynamic(this, &UAesirCompanionChatWidget::ResetConversation);
		Chat->OnCombatHandoffStarted.RemoveDynamic(this, &UAesirCompanionChatWidget::HandleCombatHandoff);
	}
	BoundChat.Reset();
}

void UAesirCompanionChatWidget::UpdateRecoveryStatus()
{
	if (!RecoveryStatus) { return; }
	const UCompanionRecoverySubsystem* Recovery = BoundRecovery.Get();
	const FString Status = Recovery && Recovery->HasStatusForChat() ? Recovery->GetStatusMessage() : FString();
	RecoveryStatus->SetText(FText::FromString(Status));
	RecoveryStatus->SetVisibility(Status.IsEmpty() ? ESlateVisibility::Collapsed : ESlateVisibility::HitTestInvisible);
	if (SynchronizationRetry) { SynchronizationRetry->SetVisibility(Status.IsEmpty() ? ESlateVisibility::Collapsed : ESlateVisibility::Visible); }
}

void UAesirCompanionChatWidget::RetrySynchronization()
{
	if (UCompanionRecoverySubsystem* Recovery = BoundRecovery.Get()) { Recovery->RetrySynchronization(); }
}

void UAesirCompanionChatWidget::FocusChatInput()
{
	if (ChatInput)
	{
		ChatInput->SetUserFocus(GetOwningPlayer());
		ChatInput->SetKeyboardFocus();
	}
	else
	{
		SetKeyboardFocus();
	}
}

void UAesirCompanionChatWidget::NativeTick(const FGeometry& Geometry, float DeltaTime)
{
	Super::NativeTick(Geometry, DeltaTime);
	StatusRefreshIn -= DeltaTime;
	const auto* Chat = BoundChat.Get();
	if (!Chat || !CompanionName || StatusRefreshIn > 0.f) return;
	StatusRefreshIn = .15f;
	const auto* Voice = GetWorld()->GetSubsystem<UAliceVoiceSubsystem>();
	const auto* Settings = UAesirGameUserSettings::Get();
	const FString VoiceStatus = Voice ? Voice->DialogueStatus() : FString();
	const FString Status = VoiceStatus.IsEmpty() ? Chat->GetChatStatus() : VoiceStatus;
	if (ChatInput)
	{
		if (ChatInput->GetIsReadOnly() && (!Voice || !Voice->IsListening())) ChatInput->SetIsReadOnly(false);
		ChatInput->SetHintText(FText::FromString(Settings && !Settings->IsVoiceInputEnabled() ?
			TEXT("对艾莉说…") : TEXT("输入文字或按住 V 说话…")));
	}
	if (RetryButton) RetryButton->SetVisibility(Chat->HasUnconfirmedMessage() ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
	if (CancelButton) CancelButton->SetVisibility(Chat->HasPendingMessage() ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
	if (LastChatStatus == Status) return;
	LastChatStatus = Status;
	if (ConnectionLabel)
	{
		ConnectionLabel->SetText(FText::FromString(Status));
		return;
	}
	CompanionName->SetText(FText::Format(NSLOCTEXT("CompanionChat", "NameStatus", "{0}  ·  {1}"),
		ChatDisplayName(Chat->GetSelectedCompanionId()), FText::FromString(Status)));
}

void UAesirCompanionChatWidget::ResetConversation()
{
	if (GetWorld())
		if (auto* Voice = GetWorld()->GetSubsystem<UAliceVoiceSubsystem>()) Voice->Cancel();
	LastChatStatus.Reset();
	StatusRefreshIn = 0.f;
	if (BoundChat.IsValid() && BoundChat->IsConnectionReset()) return;
	TranscriptLines.Reset();
	if (ConnectionLabel && TranscriptScroll) TranscriptScroll->ClearChildren();
	if (Transcript)
	{
		Transcript->SetText(FText::GetEmpty());
	}
	if (ChatInput)
	{
		ChatInput->SetText(FText::GetEmpty());
	}
	if (CompanionName)
	{
		const UCompanionChatSubsystem* Chat = BoundChat.Get();
		CompanionName->SetText(Chat ? ChatDisplayName(Chat->GetSelectedCompanionId()) : FText::GetEmpty());
	}
}

void UAesirCompanionChatWidget::AppendLine(const FString& Speaker, const FString& Message)
{
	if (Message.IsEmpty())
	{
		return;
	}
	TranscriptLines.Add(Speaker + TEXT(": ") + Message);
	if (TranscriptLines.Num() > 100)
	{
		TranscriptLines.RemoveAt(0, TranscriptLines.Num() - 100);
	}
	if (ConnectionLabel && TranscriptScroll)
	{
		using namespace AesirDialogue;
		if (TranscriptScroll->GetChildrenCount() >= 100) TranscriptScroll->RemoveChildAt(0);
		auto* Row = WidgetTree->ConstructWidget<UVerticalBox>();
		auto* Name = WidgetTree->ConstructWidget<UTextBlock>();
		auto* Body = WidgetTree->ConstructWidget<UTextBlock>();
		const bool bPlayer = Speaker == TEXT("你");
		Name->SetText(FText::FromString(Speaker));
		Name->SetFont(Font(MenuFont, 16));
		Name->SetColorAndOpacity(FSlateColor(bPlayer ? Muted : Gold));
		Body->SetText(FText::FromString(Message));
		Body->SetFont(Font(MenuFont, bPlayer ? 18 : 20));
		for (auto* Label : {Name, Body})
		{
			Label->SetShadowOffset(FVector2D(1,1));
			Label->SetShadowColorAndOpacity(FLinearColor::Black);
		}
		Body->SetColorAndOpacity(FSlateColor(bPlayer ? FLinearColor(.73f,.76f,.74f) : Ivory));
		Body->SetWrapTextAt(498.f);
		Body->SetWrappingPolicy(ETextWrappingPolicy::AllowPerCharacterWrapping);
		Body->SetLineHeightPercentage(1.06f);
		Row->AddChildToVerticalBox(Name);
		Row->AddChildToVerticalBox(Body)->SetPadding(FMargin(0,1,10,8));
		TranscriptScroll->AddChild(Row);
	}
	else if (Transcript)
	{
		Transcript->SetText(FText::FromString(FString::Join(TranscriptLines, TEXT("\n\n"))));
	}
	if (TranscriptScroll)
	{
		TranscriptScroll->ScrollToEnd();
	}
}

void UAesirCompanionChatWidget::SendMessage()
{
	if (!ChatInput)
	{
		UE_LOG(LogAesirWarden, Display, TEXT("Companion chat submit rejected: origin=button reason=INPUT_UNAVAILABLE"));
		return;
	}
	SubmitMessage(ChatInput->GetText().ToString(), TEXT("button"));
}

void UAesirCompanionChatWidget::SubmitMessage(const FString& SubmittedText, const TCHAR* Source)
{
	UCompanionChatSubsystem* Chat = BoundChat.Get();
	const FString Text = SubmittedText.TrimStartAndEnd();
	UE_LOG(LogAesirWarden, Display, TEXT("Companion chat submit: origin=%s chars=%d visible=%d combat=%d"),
		Source, Text.Len(), IsVisible(), Chat && Chat->IsCombatHandoffActive());
	if (bSubmittingMessage || !ChatInput || !Chat || !IsVisible())
	{
		UE_LOG(LogAesirWarden, Display, TEXT("Companion chat submit rejected: origin=%s reason=%s"), Source,
			bSubmittingMessage ? TEXT("SUBMIT_IN_PROGRESS") : (!ChatInput ? TEXT("INPUT_UNAVAILABLE") : (!Chat ? TEXT("SESSION_UNAVAILABLE") : TEXT("PANEL_HIDDEN"))));
		return;
	}
	if (Text.IsEmpty())
	{
		UE_LOG(LogAesirWarden, Display, TEXT("Companion chat submit rejected: origin=%s reason=EMPTY_TEXT"), Source);
		return;
	}
	if (Text.Len() > 500)
	{
		UE_LOG(LogAesirWarden, Display, TEXT("Companion chat submit rejected: origin=%s reason=TEXT_TOO_LONG"), Source);
		HandleFailure(TEXT("消息不能超过 500 个字符。"));
		return;
	}
	TGuardValue<bool> SendingGuard(bSubmittingMessage, true);
	const FText DraftBeforeDispatch = ChatInput->GetText();
	const int32 LinesBeforeDispatch = TranscriptLines.Num();
	// Keep the setup command out of chat history and the LLM request queue.
	if (Text.StartsWith(TEXT("/绑定")))
	{
		if (Chat->LinkLocalSave(Text.Mid(3))) ChatInput->SetText(FText::GetEmpty());
		FocusChatInput();
		return;
	}
	const bool bAccepted = Chat->SendChatMessage(Text);
	UE_LOG(LogAesirWarden, Display, TEXT("Companion chat submit result: origin=%s accepted=%d chars=%d"), Source, bAccepted, Text.Len());
	if (bAccepted)
	{
		AppendLine(TEXT("你"), Text);
		// Rejecting locally must not erase a message which never entered a queue.
		// A synchronous callback may also have supplied a different draft.
		if (DraftBeforeDispatch.EqualTo(ChatInput->GetText())) { ChatInput->SetText(FText::GetEmpty()); }
	}
	else if (IsVisible() && BoundChat.Get() == Chat && TranscriptLines.Num() == LinesBeforeDispatch)
	{
		AppendLine(TEXT("提示"), TEXT("消息暂未发送，输入已保留，请稍后重试。"));
	}
	if (IsVisible() && BoundChat.Get() == Chat) { FocusChatInput(); }
}

void UAesirCompanionChatWidget::HandleTextCommitted(const FText& Text, ETextCommit::Type CommitMethod)
{
	if (CommitMethod == ETextCommit::OnEnter)
	{
		SubmitMessage(Text.ToString(), TEXT("enter"));
	}
}

void UAesirCompanionChatWidget::HandleCombatHandoff()
{
	UE_LOG(LogAesirWarden, Display, TEXT("Companion chat draft preserved: reason=combat_handoff chars=%d"),
		ChatInput ? ChatInput->GetText().ToString().Len() : 0);
	AppendLine(TEXT("提示"), TEXT("正在进入战斗，未发送的内容已保留。"));
}

void UAesirCompanionChatWidget::RetryMessage()
{
	if (UCompanionChatSubsystem* Chat = BoundChat.Get())
	{
		if (!Chat->RetryLastMessage())
		{
			HandleFailure(TEXT("没有可重试的请求，或原请求预算已过期；可取消请求后重新发送。"));
		}
	}
	FocusChatInput();
}

void UAesirCompanionChatWidget::CancelMessage()
{
	if (UCompanionChatSubsystem* Chat = BoundChat.Get())
	{
		Chat->ResetConversation();
		AppendLine(TEXT("提示"), TEXT("已清除本地等待；旧回包将被忽略，可发送新消息。"));
	}
	FocusChatInput();
}

void UAesirCompanionChatWidget::HandleReply(const FCompanionChatReply& Reply)
{
	const UCompanionChatSubsystem* Chat = BoundChat.Get();
	if (Chat && IsVisible() && Reply.CompanionId == Chat->GetSelectedCompanionId())
	{
		AppendLine(ChatDisplayName(Reply.CompanionId).ToString(), Reply.ReplyText);
		if (Reply.CompanionId == TEXT("companion.alice"))
			if (auto* Voice = GetWorld()->GetSubsystem<UAliceVoiceSubsystem>()) Voice->SpeakDialogue(this, Reply.ReplyText);
	}
}

void UAesirCompanionChatWidget::HandleFailure(const FString& Error)
{
	if (BoundChat.IsValid() && IsVisible())
	{
		AppendLine(TEXT("提示"), Error);
	}
}

void UAesirCompanionChatWidget::RequestClose()
{
	if (AAesirCombatPrototypePlayerController* Controller = Cast<AAesirCombatPrototypePlayerController>(GetOwningPlayer()))
	{
		Controller->CloseCompanionChat();
	}
}

FReply UAesirCompanionChatWidget::NativeOnPreviewKeyDown(const FGeometry& Geometry, const FKeyEvent& Event)
{
	if (Event.GetKey() == EKeys::Escape)
	{
		RequestClose();
		return FReply::Handled();
	}
	return Super::NativeOnPreviewKeyDown(Geometry, Event);
}

void UAesirCompanionChatWidget::NativeDestruct()
{
	DeactivateChat();
	Super::NativeDestruct();
}
