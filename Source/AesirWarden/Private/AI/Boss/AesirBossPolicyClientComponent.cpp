// Copyright © 2026 YYchainsAw. All Rights Reserved.

#include "AI/Boss/AesirBossPolicyClientComponent.h"

#include "AesirWarden.h"
#include "AI/Boss/AesirBossObservationComponent.h"
#include "AI/Boss/AesirBossObservationTypes.h"
#include "AI/Boss/AesirBossTelemetryComponent.h"
#include "AI/Boss/AesirBossActionComponent.h"
#include "AI/Boss/AesirBossAIController.h"
#include "Dom/JsonObject.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "HAL/PlatformTime.h"
#include "HttpModule.h"
#include "Interfaces/IHttpRequest.h"
#include "Interfaces/IHttpResponse.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Services/Boss/AesirBossProcessSubsystem.h"
#include "TimerManager.h"

UAesirBossPolicyClientComponent::UAesirBossPolicyClientComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
}

void UAesirBossPolicyClientComponent::Initialize(
	AAesirBossAIController* InController,
	UAesirBossObservationComponent* InObservationComponent)
{
	Controller = InController;
	ObservationComponent = InObservationComponent;
}

void UAesirBossPolicyClientComponent::Start(AActor* InitialTarget, const FString& StyleId)
{
	Stop();
	TargetActor = InitialTarget;
	RequestedStyleId = StyleId;
	ActiveStyleId = RequestedStyleId == TEXT("balanced") ? RequestedStyleId : FString();
	ConsecutiveFailures = 0;
	bRunning = true;
	if (UAesirBossProcessSubsystem* Host = GetProcessHost(); Host && Host->IsEnabled() &&
		Host->GetState() == EAesirBossProcessState::Stopped)
	{
		Host->Start();
	}

	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().SetTimer(
			DecisionTimerHandle,
			this,
			&UAesirBossPolicyClientComponent::RequestDecision,
			DecisionIntervalSeconds,
			true,
			0.05f);
	}
}

void UAesirBossPolicyClientComponent::Stop()
{
	bRunning = false;
	if (UWorld* World = GetWorld())
		World->GetTimerManager().ClearTimer(DecisionTimerHandle);

	if (ActiveRequest.IsValid())
	{
		ActiveRequest->OnProcessRequestComplete().Unbind();
		ActiveRequest->CancelRequest();
		ActiveRequest.Reset();
	}
	TargetActor = nullptr;
	StartupWaitBeganAt = -1.0;
	RetreatReadyAt = AreaReadyAt = 0.f;
	LastExchangeAt = -1.f;
	PendingObservation = FAesirBossObservation();
	RequestedStyleId.Reset();
	ActiveStyleId.Reset();
}

void UAesirBossPolicyClientComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	Stop();
	Super::EndPlay(EndPlayReason);
}

UAesirBossProcessSubsystem* UAesirBossPolicyClientComponent::GetProcessHost() const
{
	UGameInstance* Instance = GetWorld() ? GetWorld()->GetGameInstance() : nullptr;
	return Instance ? Instance->GetSubsystem<UAesirBossProcessSubsystem>() : nullptr;
}

bool UAesirBossPolicyClientComponent::IsRunning() const
{
	return bRunning;
}

FString UAesirBossPolicyClientComponent::ResolveUnmanagedServiceBaseUrl() const
{
	FString OverrideUrl;
	if (FParse::Value(FCommandLine::Get(), TEXT("AesirBossServiceUrl="), OverrideUrl))
	{
		OverrideUrl.TrimStartAndEndInline();
		const FString LoopbackPrefix(TEXT("http://127.0.0.1:"));
		if (OverrideUrl.StartsWith(LoopbackPrefix))
		{
			const FString PortText = OverrideUrl.Mid(LoopbackPrefix.Len());
			bool bDigitsOnly = !PortText.IsEmpty() && PortText.Len() <= 5;
			for (const TCHAR Ch : PortText)
			{
				if (Ch < TEXT('0') || Ch > TEXT('9'))
				{
					bDigitsOnly = false;
					break;
				}
			}
			const int32 ParsedPort = bDigitsOnly ? FCString::Atoi(*PortText) : 0;
			if (ParsedPort >= 1 && ParsedPort <= 65535)
			{
				return OverrideUrl;
			}
		}
	}
	return ServiceBaseUrl;
}

float UAesirBossPolicyClientComponent::ResolveRequestTimeoutSeconds() const
{
	float OverrideTimeout = 0.0f;
	if (FParse::Value(FCommandLine::Get(), TEXT("AesirBossRequestTimeout="), OverrideTimeout) &&
		FMath::IsFinite(OverrideTimeout) &&
		OverrideTimeout >= 0.05f && OverrideTimeout <= 2.0f)
	{
		return OverrideTimeout;
	}
	const auto* Host = GetProcessHost();
	return Host && Host->IsEnabled() ? 0.75f : RequestTimeoutSeconds;
}

bool UAesirBossPolicyClientComponent::UpdateExchangeClock(
	const FAesirBossObservation& Previous, const FAesirBossObservation& Current, float& InOutExchangeTime)
{
	// Observe health on the regular decision tick, including while an ability
	// owns the slot. Count game time only, so pausing cannot trigger a rush.
	if (!Previous.bValid || !Current.bValid || Current.BossHealth <= 0.f || Current.TargetHealth <= 0.f ||
		InOutExchangeTime < 0.f || Current.WorldTimeSeconds < Previous.WorldTimeSeconds ||
		!FMath::IsNearlyEqual(Current.BossHealth, Previous.BossHealth) ||
		!FMath::IsNearlyEqual(Current.TargetHealth, Previous.TargetHealth))
	{
		InOutExchangeTime = Current.WorldTimeSeconds;
		return false;
	}
	return Current.WorldTimeSeconds - InOutExchangeTime >= 10.f;
}

void UAesirBossPolicyClientComponent::ApplyDecisionPacing(
	FAesirBossObservation& Observation, bool bPhaseTwo, float RetreatAt, float AreaAt, bool bStalledExchange)
{
	// Preserve a usable alternative. Never manufacture an available action
	// or turn a valid observation into an empty mask while GAS is busy.
	const bool bClose = Observation.DistanceToTarget <= 330.f;
	const bool bCanClose = Observation.bPursueAvailable || Observation.bGapCloserSkillAvailable;
	const bool bCanStrike = bClose && (Observation.bLightAttackAvailable || Observation.bHeavyAttackAvailable);
	const bool bReengage = bStalledExchange && !Observation.bTargetAttacking;
	if (bReengage && !bClose && Observation.bPursueAvailable)
	{
		// Approach before starting a stationary sequence. Preserve the model's
		// choice between walking in and a legal motion-warped gap closer.
		Observation.bLightAttackAvailable = Observation.bHeavyAttackAvailable = false;
		Observation.bUnblockableAreaSkillAvailable = Observation.bDefendAvailable = false;
		Observation.bDodgeAvailable = Observation.bDisengageAvailable = false;
		return;
	}
	if (bReengage && bClose && (bCanStrike || Observation.bDefendAvailable))
	{
		// A pursuit can finish before the weapon cooldown. Let the boss guard
		// in place instead of immediately dodging back out of melee range.
		Observation.bDodgeAvailable = Observation.bDisengageAvailable = false;
	}
	if (!bCanClose && !bCanStrike) return;

	// Only the gap closer warps toward the target. Do not commit to a long
	// stationary blade sequence across the arena when pursuit is available.
	const bool bBeyondReach = Observation.DistanceToTarget > 530.f;
	if (bBeyondReach && Observation.bPursueAvailable)
	{
		Observation.bLightAttackAvailable = false;
		Observation.bHeavyAttackAvailable = false;
	}

	// Closing the gap after a retreat should buy a melee exchange. Keep
	// defensive options when there is no usable attack or pursuit instead.
	const bool bRetreatCooling = Observation.WorldTimeSeconds < RetreatAt;
	const bool bHoldGround = bPhaseTwo
		? bRetreatCooling || (!bClose && bCanClose)
		: bRetreatCooling && (bCanStrike || (!bClose && Observation.bPursueAvailable));
	if (bHoldGround)
	{
		Observation.bDodgeAvailable = false;
		Observation.bDisengageAvailable = false;
	}
	if (Observation.WorldTimeSeconds < AreaAt || (bBeyondReach && bCanClose))
		Observation.bUnblockableAreaSkillAvailable = false;
}

void UAesirBossPolicyClientComponent::RequestDecision()
{
	if (!bRunning || ActiveRequest.IsValid() ||
		!IsValid(Controller) || !IsValid(ObservationComponent))
	{
		return;
	}

	FString DecisionBaseUrl = ResolveUnmanagedServiceBaseUrl();
	if (UAesirBossProcessSubsystem* Host = GetProcessHost(); Host && Host->IsEnabled())
	{
		// Wait only for a cold start. Do not capture a stale observation or extend
		// the deadline on each poll. A failed host still falls back immediately.
		if (Host->GetState() == EAesirBossProcessState::Starting)
		{
			constexpr double StartupGraceSeconds = 2.0;
			const double Now = FPlatformTime::Seconds();
			if (StartupWaitBeganAt < 0.0)
			{
				StartupWaitBeganAt = Now;
				UE_LOG(LogAesirWarden, Display, TEXT("Boss RL waiting for local startup."));
			}
			if (Now - StartupWaitBeganAt >= StartupGraceSeconds)
				Controller->ActivateBehaviorTreeFallback(TEXT("local_process_startup_grace_expired"));
			return;
		}
		if (!Host->IsReady())
		{
			Stop();
			Controller->ActivateBehaviorTreeFallback(TEXT("local_process_") + Host->GetFailureReason());
			return;
		}
		if (StartupWaitBeganAt >= 0.0)
		{
			UE_LOG(LogAesirWarden, Display, TEXT("Boss RL startup resumed: wait_ms=%.1f"),
				(FPlatformTime::Seconds() - StartupWaitBeganAt) * 1000.0);
			StartupWaitBeganAt = -1.0;
		}
		DecisionBaseUrl = Host->GetServiceBaseUrl();
		if (ActiveStyleId.IsEmpty())
			ActiveStyleId = Host->SupportsStyle(RequestedStyleId) ? RequestedStyleId : TEXT("balanced");
	}
	else if (ActiveStyleId.IsEmpty())
	{
		RequestStyleHealth(DecisionBaseUrl);
		return;
	}

	AActor* Target = ResolveTarget();
	if (!IsValid(Target))
		return;

	if (TargetActor != Target) LastExchangeAt = -1.f;
	TargetActor = Target;
	FAesirBossObservation Observation = ObservationComponent->CaptureObservation(Target);
	if (!Observation.bValid ||
		Observation.SchemaVersion !=
			FAesirBossObservation::CurrentSchemaVersion)
	{
		RegisterFailure(TEXT("invalid_observation"));
		return;
	}
	// The service and telemetry see the same mask. Keep the model in
	// charge of the choice, including which attack to use after a dodge.
	const auto* Actions = Controller->GetBossActionComponent();
	if (IsValid(Actions))
	{
		const bool bStalled = UpdateExchangeClock(PendingObservation, Observation, LastExchangeAt);
		ApplyDecisionPacing(Observation, Actions->IsPhaseTwo(), RetreatReadyAt, AreaReadyAt, bStalled);
	}
	PendingObservation = Observation;

	TArray<TSharedPtr<FJsonValue>> ObservationValues;
	for (const float Value : Observation.ToFeatureVector())
	{
		ObservationValues.Add(
			MakeShared<FJsonValueNumber>(
				FMath::Clamp(Value, 0.0f, 1.0f)));
	}

	const FString RequestId = FGuid::NewGuid().ToString(
		EGuidFormats::DigitsWithHyphensLower);
	const TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetStringField(TEXT("protocol_version"), TEXT("1.0"));
	Root->SetStringField(TEXT("request_id"), RequestId);
	Root->SetNumberField(
		TEXT("schema_version"),
		FAesirBossObservation::CurrentSchemaVersion);
	Root->SetNumberField(TEXT("sequence"), Observation.Sequence);
	Root->SetArrayField(TEXT("observation"), ObservationValues);
	if (ActiveStyleId != TEXT("balanced"))
		Root->SetStringField(TEXT("style_id"), ActiveStyleId);

	FString Body;
	const TSharedRef<TJsonWriter<>> Writer =
		TJsonWriterFactory<>::Create(&Body);
	FJsonSerializer::Serialize(Root, Writer);

	const TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request =
		FHttpModule::Get().CreateRequest();
	Request->SetURL(
		DecisionBaseUrl + TEXT("/v1/boss/policy/decide"));
	Request->SetVerb(TEXT("POST"));
	Request->SetTimeout(ResolveRequestTimeoutSeconds());
	Request->SetHeader(TEXT("Content-Type"), TEXT("application/json"));
	Request->SetContentAsString(Body);

	const double RequestStartedSeconds = FPlatformTime::Seconds();
	Request->OnProcessRequestComplete().BindUObject(
		this,
		&UAesirBossPolicyClientComponent::HandleDecisionResponse,
		RequestId,
		Observation.Sequence,
		RequestStartedSeconds);

	ActiveRequest = Request;
	if (!Request->ProcessRequest())
	{
		ActiveRequest.Reset();
		RegisterFailure(TEXT("request_not_started"));
	}
}

void UAesirBossPolicyClientComponent::RequestStyleHealth(const FString& BaseUrl)
{
	const auto Request = FHttpModule::Get().CreateRequest();
	Request->SetURL(BaseUrl + TEXT("/health"));
	Request->SetVerb(TEXT("GET"));
	Request->SetTimeout(ResolveRequestTimeoutSeconds());
	Request->OnProcessRequestComplete().BindUObject(this, &ThisClass::HandleStyleHealth);
	ActiveRequest = Request;
	if (!Request->ProcessRequest())
	{
		ActiveRequest.Reset();
		RegisterFailure(TEXT("style_health_not_started"));
	}
}

void UAesirBossPolicyClientComponent::HandleStyleHealth(
	FHttpRequestPtr Request, FHttpResponsePtr Response, bool bSucceeded)
{
	if (ActiveRequest != Request)
		return;
	ActiveRequest.Reset();
	if (!bRunning)
		return;

	TSharedPtr<FJsonObject> Root;
	if (!bSucceeded || !Response.IsValid() || Response->GetResponseCode() != 200 ||
		!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Response->GetContentAsString()), Root) ||
		!Root.IsValid())
	{
		RegisterFailure(TEXT("style_health_unavailable"));
		return;
	}

	const TSharedPtr<FJsonObject>* Styles = nullptr;
	const TSharedPtr<FJsonObject>* Style = nullptr;
	bool bLoaded = false;
	const bool bSupported = Root->TryGetObjectField(TEXT("styles"), Styles) &&
		(*Styles)->TryGetObjectField(RequestedStyleId, Style) &&
		(*Style)->HasTypedField<EJson::Boolean>(TEXT("loaded")) &&
		(*Style)->TryGetBoolField(TEXT("loaded"), bLoaded) && bLoaded;
	ActiveStyleId = bSupported ? RequestedStyleId : TEXT("balanced");
}

void UAesirBossPolicyClientComponent::HandleDecisionResponse(
	FHttpRequestPtr Request,
	FHttpResponsePtr Response,
	bool bSucceeded,
	FString ExpectedRequestId,
	int64 ExpectedSequence,
	double RequestStartedSeconds)
{
	if (ActiveRequest != Request)
		return;
	ActiveRequest.Reset();
	if (!bRunning)
		return;

	if (!bSucceeded || !Response.IsValid() ||
		Response->GetResponseCode() != 200)
	{
		RegisterFailure(TEXT("http_failure"));
		return;
	}

	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader =
		TJsonReaderFactory<>::Create(Response->GetContentAsString());
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		RegisterFailure(TEXT("invalid_json"));
		return;
	}

	FString ResponseRequestId;
	FString ProtocolVersion;
	FString ModelId;
	FString Reason;
	double ResponseSequence = -1.0;
	double SchemaVersion = -1.0;
	double InferenceMilliseconds = -1.0;
	bool bActionable = false;
	// TryGet* permits JSON type coercion. A malformed response must count as a
	// failure rather than resetting an existing failure streak.
	if (!Root->HasTypedField<EJson::String>(TEXT("protocol_version")) ||
		!Root->HasTypedField<EJson::String>(TEXT("request_id")) ||
		!Root->HasTypedField<EJson::String>(TEXT("model_id")) ||
		!Root->HasTypedField<EJson::String>(TEXT("reason")) ||
		!Root->HasTypedField<EJson::Number>(TEXT("sequence")) ||
		!Root->HasTypedField<EJson::Number>(TEXT("schema_version")) ||
		!Root->HasTypedField<EJson::Number>(TEXT("inference_milliseconds")) ||
		!Root->HasTypedField<EJson::Boolean>(TEXT("actionable")) ||
		!Root->TryGetStringField(TEXT("protocol_version"), ProtocolVersion) ||
		!Root->TryGetStringField(TEXT("request_id"), ResponseRequestId) ||
		!Root->TryGetStringField(TEXT("model_id"), ModelId) ||
		!Root->TryGetStringField(TEXT("reason"), Reason) ||
		!Root->TryGetNumberField(TEXT("sequence"), ResponseSequence) ||
		!Root->TryGetNumberField(TEXT("schema_version"), SchemaVersion) ||
		!Root->TryGetNumberField(TEXT("inference_milliseconds"), InferenceMilliseconds) ||
		!Root->TryGetBoolField(TEXT("actionable"), bActionable) ||
		ProtocolVersion != TEXT("1.0") ||
		ResponseRequestId != ExpectedRequestId ||
		!FMath::IsFinite(ResponseSequence) ||
		ResponseSequence != static_cast<double>(ExpectedSequence) ||
		PendingObservation.Sequence != ExpectedSequence ||
		ModelId.TrimStartAndEnd().IsEmpty() ||
		Reason.TrimStartAndEnd().IsEmpty() ||
		!FMath::IsFinite(SchemaVersion) ||
		SchemaVersion != FAesirBossObservation::CurrentSchemaVersion ||
		!FMath::IsFinite(InferenceMilliseconds) || InferenceMilliseconds < 0.0)
	{
		RegisterFailure(TEXT("protocol_mismatch"));
		return;
	}

	FString ResponseStyleId = TEXT("balanced");
	if ((Root->HasField(TEXT("style_id")) &&
		(!Root->HasTypedField<EJson::String>(TEXT("style_id")) ||
		 !Root->TryGetStringField(TEXT("style_id"), ResponseStyleId))) ||
		!ResponseStyleId.Equals(ActiveStyleId, ESearchCase::CaseSensitive))
	{
		RegisterFailure(TEXT("style_mismatch"));
		return;
	}

	int32 ActionId = INDEX_NONE;
	if (bActionable)
	{
		double ActionValue = -1.0;
		if (!Root->HasTypedField<EJson::Number>(TEXT("action_id")) ||
			!Root->TryGetNumberField(TEXT("action_id"), ActionValue))
		{
			RegisterFailure(TEXT("missing_action"));
			return;
		}

		// Validate before converting: fractional and out-of-range numbers must
		// never be truncated (or overflow) into an executable action.
		if (!FMath::IsFinite(ActionValue) ||
			ActionValue < static_cast<int32>(EAesirBossAction::LightAttack) ||
			ActionValue > static_cast<int32>(EAesirBossAction::UnblockableAreaSkill) ||
			ActionValue == static_cast<int32>(EAesirBossAction::UseAbility) ||
			FMath::FloorToDouble(ActionValue) != ActionValue)
		{
			RegisterFailure(TEXT("invalid_action"));
			return;
		}
		ActionId = static_cast<int32>(ActionValue);
		// Check the exact mask sent to the model. GAS still validates the
		// current world state separately when this response is executed.
		constexpr int32 ActionCount = static_cast<int32>(EAesirBossAction::UnblockableAreaSkill) + 1;
		constexpr int32 MaskStart = FAesirBossObservation::FeatureCount - ActionCount;
		if (PendingObservation.ToFeatureVector()[MaskStart + ActionId] < 0.5f)
		{
			RegisterFailure(TEXT("masked_action"));
			return;
		}
	}
	else if (Root->HasField(TEXT("action_id")) &&
		!Root->HasTypedField<EJson::Null>(TEXT("action_id")))
	{
		RegisterFailure(TEXT("invalid_action"));
		return;
	}

	if (UAesirBossProcessSubsystem* Host = GetProcessHost(); Host && Host->IsEnabled())
	{
		if (!Host->IsReady())
		{
			Stop();
			if (IsValid(Controller))
			{
				Controller->ActivateBehaviorTreeFallback(TEXT("local_process_") + Host->GetFailureReason());
			}
			return;
		}
		FString ReleaseId, ModelSha256;
		if (!Root->TryGetStringField(TEXT("release_id"), ReleaseId) ||
			!Root->TryGetStringField(TEXT("model_sha256"), ModelSha256) ||
			!Host->MatchesModel(ResponseStyleId, ModelId, ReleaseId, ModelSha256))
		{
			RegisterFailure(TEXT("local_model_identity_mismatch"));
			return;
		}
	}

	// Only a complete valid response, including a legitimate no-action
	// response, can recover the failure streak or change model provenance.
	ResetFailures();
	if (!IsValid(Controller))
		return;
	if (UAesirBossTelemetryComponent* Telemetry =
		Controller->GetBossTelemetryComponent())
	{
		Telemetry->SetPolicyIdentifier(ModelId);
		Telemetry->SetPolicyStyle(ResponseStyleId);
	}
	if (!bActionable)
		return;

	// Execute only against the actor used to build this request. A replacement
	// pawn must receive a fresh observation on the next decision tick.
	AActor* Target = TargetActor.Get();
	if (!IsValid(Target))
		return;

	const float RoundTripMilliseconds = static_cast<float>(
		(FPlatformTime::Seconds() - RequestStartedSeconds) * 1000.0);
	const auto Outcome = Controller->ExecuteBossPolicyDecision(
		static_cast<EAesirBossAction>(ActionId), Target, RoundTripMilliseconds, PendingObservation);
	if (!bRunning || Outcome.Result != EAesirBossActionResult::Accepted) return;
	// Count the action actually started, not an out-of-range area proposal
	// that the controller converted to an approach.
	const auto* Actions = Controller->GetBossActionComponent();
	const bool bPhaseTwo = Actions && Actions->IsPhaseTwo();
	if (Outcome.Action == EAesirBossAction::Dodge || Outcome.Action == EAesirBossAction::Disengage)
		RetreatReadyAt = Outcome.WorldTimeSeconds + (bPhaseTwo ? 3.25f : 3.f);
	else if (Outcome.Action == EAesirBossAction::UnblockableAreaSkill)
		AreaReadyAt = Outcome.WorldTimeSeconds + (bPhaseTwo ? 7.5f : 10.f);
}

AActor* UAesirBossPolicyClientComponent::ResolveTarget() const
{
	if (IsValid(TargetActor))
		return TargetActor;
	return UGameplayStatics::GetPlayerPawn(this, 0);
}

void UAesirBossPolicyClientComponent::RegisterFailure(
	const FString& Reason)
{
	++ConsecutiveFailures;
	UE_LOG(
		LogAesirWarden,
		Warning,
		TEXT("Boss policy request failed: reason=%s count=%d/%d"),
		*Reason,
		ConsecutiveFailures,
		MaxConsecutiveFailures);

	if (ConsecutiveFailures >= MaxConsecutiveFailures &&
		IsValid(Controller))
	{
		Stop();
		Controller->ActivateBehaviorTreeFallback(Reason);
	}
}

void UAesirBossPolicyClientComponent::ResetFailures()
{
	ConsecutiveFailures = 0;
}
