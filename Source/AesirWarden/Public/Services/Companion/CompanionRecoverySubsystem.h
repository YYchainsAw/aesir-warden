#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "HttpFwd.h"
#include "Services/Companion/CompanionReceiptOutbox.h"
#include "Services/Companion/CompanionRecoveryProtocol.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "CompanionRecoverySubsystem.generated.h"

DECLARE_DYNAMIC_MULTICAST_DELEGATE(FOnCompanionRecoveryStatusChanged);

/** Persists actual execution feedback. Recovery responses never enter an action dispatcher. */
UCLASS()
class AESIRWARDEN_API UCompanionRecoverySubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	/** Called only with an identity returned by authenticated discovery/binding. */
	void ObserveBinding(const CompanionScoped::FBinding& Binding, const FString& Origin);
	void SuspendSession();
	bool CaptureExecution(const CompanionScoped::FBinding& Binding, const FString& Origin,
		const CompanionCombat::FReceipt& Receipt, const FString& LiveRequestId);
	void ConfirmExecution(const CompanionScoped::FBinding& Binding, const FString& Origin,
		const CompanionCombat::FReceipt& Receipt);
	/** A validated live acknowledgement can arrive after travel closes or replaces the session. */
	void ConfirmDetachedExecution(const CompanionScoped::FBinding& Binding, const FString& Origin,
		const CompanionCombat::FReceipt& Receipt);
	void ReleaseEncounter(const CompanionScoped::FBinding& Binding);

	UFUNCTION(BlueprintPure, Category = "Aesir|Companion Recovery")
	int32 GetPendingReceiptCount() const { return Outbox.GetItems().Num(); }
	UFUNCTION(BlueprintPure, Category = "Aesir|Companion Recovery")
	FString GetStatusMessage() const;
	// A server without offline history can still carry live chat and commands.
	bool HasStatusForChat() const { return !bUnavailable || bStorageFailure || bCaptureFailure || GetPendingReceiptCount() > 0; }
	UFUNCTION(BlueprintPure, Category = "Aesir|Companion Recovery")
	FString GetLastErrorCode() const { return LastErrorCode; }
	UFUNCTION(BlueprintCallable, Category = "Aesir|Companion Recovery")
	void RetrySynchronization();

#if WITH_DEV_AUTOMATION_TESTS
	// Require the state response and a bound run. Discovery alone cannot pass a travel check.
	bool ReadRecoveryForTest(CompanionScoped::FBinding& OutBinding, FString& OutGeneration) const
	{
		if (!bSessionActive || !bHasState || bUnavailable || bStorageFailure || !LastErrorCode.IsEmpty() ||
			CurrentBinding.RunId.IsEmpty() || CurrentBinding.RunBindingId.IsEmpty() || CaptureSaveGeneration.IsEmpty())
			return false;
		OutBinding = CurrentBinding;
		OutGeneration = CaptureSaveGeneration;
		return true;
	}
#endif

	UPROPERTY(BlueprintAssignable, Category = "Aesir|Companion Recovery")
	FOnCompanionRecoveryStatusChanged OnStatusChanged;

private:
	friend struct FCompanionRecoveryHttpAccess;
	friend class FCompanionRecoveryLifecycleTest;
	bool IsCurrentSession(int64 Generation);
	bool TickRecovery(float DeltaTime);
	void FetchState();
	void CheckDirective(const CompanionRecovery::FOutboxItem& Item);
	void ArchiveReceipt(const CompanionRecovery::FOutboxItem& Item);
	FHttpRequestPtr MakeRequest(const FString& Path, const TSharedPtr<FJsonObject>& Body = nullptr) const;
	bool ReadResponse(FHttpResponsePtr Response, bool bSucceeded, TSharedPtr<FJsonObject>& Root,
		FString& Code) const;
	void Failed(const FString& Code, bool bPermanent = false);
	void PublishStatus();
	void CancelTransport();
	void ResetSession();
	int32 FindItem(const CompanionRecovery::FOutboxItem& Item) const;
	bool CanArchive(const CompanionRecovery::FOutboxItem& Item) const;
	static bool SameScope(const CompanionScoped::FBinding& A, const CompanionScoped::FBinding& B);
	static FString ItemKey(const CompanionRecovery::FOutboxItem& Item);

	CompanionRecovery::FReceiptOutbox Outbox;
	CompanionRecovery::FState State;
	CompanionScoped::FBinding CurrentBinding;
	FString ServiceOrigin;
	FString BearerToken;
	FString StorageRoot;
	FString CaptureSaveGeneration;
	FString LastErrorCode;
	FString LastPublishedStatus;
	FString LastPublishedCode;
	TSet<FString> VerifiedDirectives;
	TSet<FString> HeldItems;
	TSet<FString> ReleasedEncounters;
	FHttpRequestPtr ActiveRequest;
	FTSTicker::FDelegateHandle TickerHandle;
	int64 ContextGeneration = 0;
	int32 Failures = 0;
	int32 LastPublishedCount = -1;
	bool bLastPublishedHasState = false;
	double NextAttemptAt = 0.0;
	bool bEnabled = true;
	bool bSessionActive = false;
	bool bHasState = false;
	bool bUnavailable = false;
	bool bStorageFailure = false;
	bool bCaptureFailure = false;
};
