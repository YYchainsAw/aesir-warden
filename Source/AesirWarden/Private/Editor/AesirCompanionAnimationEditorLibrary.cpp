#include "Editor/AesirCompanionAnimationEditorLibrary.h"

#include "AesirWarden.h"

#if WITH_EDITOR
#include "AI/Companion/AliceDialogue.h"
#include "Algo/Find.h"
#include "Animation/AnimData/IAnimationDataModel.h"
#include "AnimGraphNode_Root.h"
#include "AnimGraphNode_Slot.h"
#include "Animation/AnimBlueprint.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimData/IAnimationDataController.h"
#include "Animation/Skeleton.h"
#include "AnimNotifies/AnimNotify_PlayMontageNotify.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Characters/Companion/AesirCompanionCharacter.h"
#include "Components/SkeletalMeshComponent.h"
#include "ControlRig.h"
#include "ControlRigObjectBinding.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraphPin.h"
#include "Editor.h"
#include "Engine/SkeletalMesh.h"
#include "HAL/FileManager.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/CompilerResultsLog.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/CommandLine.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/Package.h"
#include "UObject/MetaData.h"
#include "UObject/SavePackage.h"
#include "UObject/UnrealType.h"

namespace AesirCompanionAnimationEditor
{
constexpr TCHAR CompanionPath[] = TEXT("/Game/Aesir/Characters/Companions/BP_AliceCompanion.BP_AliceCompanion");
constexpr TCHAR AnimBlueprintPath[] = TEXT("/Game/Aesir/Animations/Companions/Alice/ABP_Alice.ABP_Alice");
constexpr TCHAR SkeletonPath[] = TEXT("/Game/ThirdParty/Epic/ParagonSparrow/Characters/Heroes/Sparrow/Meshes/Sparrow_Skeleton.Sparrow_Skeleton");
constexpr TCHAR MeshPath[] = TEXT("/Game/ThirdParty/Epic/ParagonSparrow/Characters/Heroes/Sparrow/Meshes/Sparrow.Sparrow");
constexpr TCHAR ClipPackagePrefix[] = TEXT("/Game/ThirdParty/Epic/ParagonSparrow/Characters/Heroes/Sparrow/Animations/");
constexpr TCHAR SourcePrefix[] = TEXT("/Game/ParagonSparrow/Characters/Heroes/Sparrow/Animations/");
constexpr TCHAR MontagePrefix[] = TEXT("/Game/Aesir/Animations/Companions/Alice/Montages/");
const FName HitName(TEXT("CompanionCombatHit"));
const FName SlotName(TEXT("DefaultSlot"));
TArray<TSharedPtr<FJsonValue>> SourceNotificationObservations;

struct FAnimationSpec
{
	const TCHAR* Sequence;
	const TCHAR* Montage;
	const TCHAR* Property;
	const TCHAR* RateProperty;
	float HitFraction;
};
const FAnimationSpec Specs[] = {
	{TEXT("Primary_Fire_Med"), TEXT("AM_Alice_BasicAttack"), TEXT("BasicAttackMontage"), TEXT("BasicAttackPlayRate"), 0.32f},
	{TEXT("Q_Ability"), TEXT("AM_Alice_Explosion"), TEXT("ExplosionMontage"), TEXT("ExplosionPlayRate"), 0.45f},
};

float HitTimeFor(const UAnimSequence* Sequence, const FAnimationSpec& Spec)
{
	float Time = 0.0f;
	const FString& Metadata = Sequence->GetOutermost()->GetMetaData().GetValue(Sequence, TEXT("AesirCompanionHitTime"));
	if (LexTryParseString(Time, *Metadata) && Time > 0.0f && Time < Sequence->GetPlayLength()) { return Time; }
	return Sequence->GetPlayLength() * Spec.HitFraction;
}

bool Fail(const TCHAR* Message)
{
	UE_LOG(LogAesirWarden, Error, TEXT("Companion animation setup: %s"), Message);
	return false;
}

FString ObjectPath(const FString& Package) { return Package + TEXT(".") + FPackageName::GetLongPackageAssetName(Package); }

template<class T> T* Load(const FString& Path) { return LoadObject<T>(nullptr, *Path, nullptr, LOAD_NoWarn); }

bool Save(UObject* Asset)
{
	const FString Filename = FPackageName::LongPackageNameToFilename(Asset->GetOutermost()->GetName(), FPackageName::GetAssetPackageExtension());
	IFileManager::Get().MakeDirectory(*FPaths::GetPath(Filename), true);
	Asset->MarkPackageDirty();
	FSavePackageArgs Args;
	Args.TopLevelFlags = RF_Public | RF_Standalone;
	Args.SaveFlags = SAVE_NoError;
	return UPackage::SavePackage(Asset->GetOutermost(), Asset, *Filename, Args);
}

bool SameRawBones(const USkeleton* Source, const USkeleton* Target)
{
	if (!Source || !Target) { return false; }
	const FReferenceSkeleton& A = Source->GetReferenceSkeleton();
	const FReferenceSkeleton& B = Target->GetReferenceSkeleton();
	if (A.GetRawBoneNum() != B.GetRawBoneNum()) { return false; }
	for (int32 Index = 0; Index < A.GetRawBoneNum(); ++Index)
	{
		if (A.GetBoneName(Index) != B.GetBoneName(Index) || A.GetParentIndex(Index) != B.GetParentIndex(Index) ||
			!A.GetRefBonePose()[Index].Equals(B.GetRefBonePose()[Index], 0.001f)) { return false; }
	}
	return true;
}

bool HasOutputSlot(const UAnimBlueprint* Blueprint)
{
	if (!Blueprint) { return false; }
	TArray<UAnimGraphNode_Root*> Roots;
	FBlueprintEditorUtils::GetAllNodesOfClass(Blueprint, Roots);
	for (const UAnimGraphNode_Root* Root : Roots)
	{
		if (!Root || Root->GetGraph()->GetFName() != TEXT("AnimGraph")) { continue; }
		for (const UEdGraphPin* Pin : Root->Pins)
		{
			if (Pin->Direction != EGPD_Input) { continue; }
			for (const UEdGraphPin* Link : Pin->LinkedTo)
			{
				const UAnimGraphNode_Slot* Slot = Link ? Cast<UAnimGraphNode_Slot>(Link->GetOwningNode()) : nullptr;
				if (!Slot || Slot->Node.SlotName != SlotName) { continue; }
				for (const UEdGraphPin* Source : Slot->Pins)
				{
					if (Source->Direction == EGPD_Input && Source->PinName == TEXT("Source") && Source->LinkedTo.Num() == 1) { return true; }
				}
			}
		}
	}
	return false;
}

bool CreateShotMontage(UAnimMontage*& Montage, const FString& Package, UAnimSequence* Sequence, float HitTime, float DrawSeconds = 0.f)
{
	UAnimMontage* Dynamic = UAnimMontage::CreateSlotAnimationAsDynamicMontage(Sequence, SlotName, 0.08f, 0.12f, 1.0f, 1);
	if (!Dynamic) { return Fail(TEXT("could not create a montage from the compatible combat animation.")); }
	Montage = DuplicateObject<UAnimMontage>(Dynamic, CreatePackage(*Package), FName(*FPackageName::GetLongPackageAssetName(Package)));
	Montage->ClearFlags(RF_Transient);
	Montage->SetFlags(RF_Public | RF_Standalone | RF_Transactional);
	// Dynamic montages set the runtime length directly. A saved UE 5.8
	// montage also needs its editor data model duration initialized.
	Montage->GetController().SetFrameRate(Sequence->GetSamplingFrameRate(), false);
	Montage->SetCompositeLength(Sequence->GetPlayLength());
	if (DrawSeconds > 0.f)
	{
		// Sparrow loops start at full draw. Play the draw at the tail first,
		// then the release and recovery, preserving the original loop length.
		auto& Segments = Montage->SlotAnimTracks[0].AnimTrack.AnimSegments;
		FAnimSegment Recovery = Segments[0];
		Segments[0].AnimStartTime = Sequence->GetPlayLength() - DrawSeconds;
		Recovery.AnimEndTime = Segments[0].AnimStartTime;
		Recovery.StartPos = DrawSeconds;
		Segments.Add(Recovery);
	}
	UAnimNotify_PlayMontageNotify* Notify = NewObject<UAnimNotify_PlayMontageNotify>(Montage, TEXT("CompanionCombatHitNotify"), RF_Transactional);
	FNameProperty* NotifyNameProperty = FindFProperty<FNameProperty>(Notify->GetClass(), TEXT("NotifyName"));
	if (!NotifyNameProperty) { return Fail(TEXT("engine montage notification schema changed.")); }
	NotifyNameProperty->SetPropertyValue_InContainer(Notify, HitName);
	FAnimNotifyEvent& Event = Montage->Notifies.AddDefaulted_GetRef();
	Event.NotifyName = HitName;
	Event.Notify = Notify;
	Event.MontageTickType = EMontageNotifyTickType::BranchingPoint;
	Event.Link(Montage, HitTime);
	Montage->PostEditChange();
	FAssetRegistryModule::AssetCreated(Montage);
	return true;
}

bool ValidateMontage(const UAnimMontage* Montage, const UAnimSequence* Sequence, const USkeleton* Skeleton, float HitTime, float DrawSeconds = 0.f)
{
	if (!Montage || !Sequence || Montage->GetSkeleton() != Skeleton || Montage->SlotAnimTracks.Num() != 1 ||
		Montage->SlotAnimTracks[0].SlotName != SlotName || Montage->SlotAnimTracks[0].AnimTrack.AnimSegments.Num() != (DrawSeconds > 0.f ? 2 : 1) ||
		Montage->SlotAnimTracks[0].AnimTrack.AnimSegments[0].GetAnimReference() != Sequence ||
		!FMath::IsNearlyEqual(Montage->GetPlayLength(), Sequence->GetPlayLength(), 0.0001f) || Montage->Notifies.Num() != 1)
	{
		UE_LOG(LogAesirWarden, Display, TEXT("Montage validation: %s skeleton=%s expected=%s slots=%d length=%f expected=%f notifies=%d"),
			*GetPathNameSafe(Montage), *GetPathNameSafe(Montage ? Montage->GetSkeleton() : nullptr), *GetPathNameSafe(Skeleton),
			Montage ? Montage->SlotAnimTracks.Num() : -1, Montage ? Montage->GetPlayLength() : -1.0f,
			Sequence ? Sequence->GetPlayLength() : -1.0f, Montage ? Montage->Notifies.Num() : -1);
		return false;
	}
	if (DrawSeconds > 0.f)
	{
		const auto& Segments = Montage->SlotAnimTracks[0].AnimTrack.AnimSegments;
		if (Segments[1].GetAnimReference() != Sequence ||
			!FMath::IsNearlyEqual(Segments[0].GetLength(), DrawSeconds, 0.0001f) ||
			!FMath::IsNearlyEqual(Segments[1].StartPos, DrawSeconds, 0.0001f) ||
			!FMath::IsNearlyEqual(Segments[1].AnimEndTime, Segments[0].AnimStartTime, 0.0001f))
			return false;
	}
	const FAnimNotifyEvent& Event = Montage->Notifies[0];
	const UAnimNotify_PlayMontageNotify* Notify = Cast<UAnimNotify_PlayMontageNotify>(Event.Notify);
	const bool bValid = Notify && Notify->GetNotifyName() == HitName.ToString() && Event.IsBranchingPoint() &&
		FMath::IsNearlyEqual(Event.GetTime(), HitTime, 0.001f);
	if (!bValid)
	{
		UE_LOG(LogAesirWarden, Display, TEXT("Montage notify validation: %s class=%s name=%s branch=%d time=%f expected=%f"),
			*Montage->GetPathName(), *GetNameSafe(Event.Notify), Notify ? *Notify->GetNotifyName() : TEXT("none"),
			Event.IsBranchingPoint(), Event.GetTime(), HitTime);
	}
	return bValid;
}

UAnimSequence* CopySparrowClip(UAnimSequence* Source, const FString& TargetPackage, USkeleton* Skeleton, USkeletalMesh* Mesh)
{
	UAnimSequence* Copy = DuplicateObject<UAnimSequence>(Source, CreatePackage(*TargetPackage), FName(*FPackageName::GetLongPackageAssetName(TargetPackage)));
	Copy->ClearFlags(RF_Transient);
	Copy->SetFlags(RF_Public | RF_Standalone | RF_Transactional);
	Copy->SetSkeleton(Skeleton);
	// UE 5.8's duplicated sequencer model retains its FK rig's transient
	// binding to the source skeleton. Rebind only rigs owned by this copy
	// before PostEditChange validates the tracks against the target.
	TArray<UObject*> Subobjects;
	GetObjectsWithOuter(Copy, Subobjects, EGetObjectsFlags::IncludeNestedObjects);
	for (UObject* Subobject : Subobjects)
	{
		if (UControlRig* Rig = Cast<UControlRig>(Subobject))
		{
			Rig->SetObjectBinding(MakeShared<FControlRigObjectBinding>());
			Rig->GetObjectBinding()->BindToObject(Skeleton);
		}
	}
	Copy->SetPreviewMesh(Mesh, false);
	Copy->ClearRetargetSourceAsset();
	Copy->RetargetSource = NAME_None;
	Copy->bEnableRootMotion = false;
	Copy->bForceRootLock = true;
	Copy->RootMotionRootLock = ERootMotionRootLock::AnimFirstFrame;
	Copy->Notifies.Reset();
	return Copy;
}

bool RestoreSequences(const FString& SourceProjectDirectory, USkeleton* Skeleton, USkeletalMesh* Mesh)
{
	bool bNeedsRestore = false;
	for (const FAnimationSpec& Spec : Specs)
	{
		const FString Package = FString(ClipPackagePrefix) + Spec.Sequence;
		UAnimSequence* Existing = Load<UAnimSequence>(ObjectPath(Package));
		if (Existing)
		{
			if (Existing->GetSkeleton() != Skeleton || Existing->GetPlayLength() <= 0.0f) { return Fail(TEXT("an existing local animation has an incompatible skeleton.")); }
		}
		else if (FPackageName::DoesPackageExist(Package)) { return Fail(TEXT("an existing animation package could not be loaded; preserving it.")); }
		else { bNeedsRestore = true; }
	}
	if (!bNeedsRestore) { return true; }
	const FString SourceContent = FPaths::ConvertRelativePathToFull(FPaths::Combine(SourceProjectDirectory, TEXT("Content/ParagonSparrow/")));
	for (const FAnimationSpec& Spec : Specs)
	{
		if (!FPaths::FileExists(FPaths::Combine(SourceContent, TEXT("Characters/Heroes/Sparrow/Animations/"), FString(Spec.Sequence) + TEXT(".uasset"))))
		{
			return Fail(TEXT("complete local Sparrow source project is required to restore both combat clips."));
		}
	}
	struct FMountGuard
	{
		FString Content;
		explicit FMountGuard(const FString& InContent) : Content(InContent)
		{
			Content.RemoveFromEnd(TEXT("/")); Content += TEXT("/");
			FPackageName::RegisterMountPoint(TEXT("/Game/ParagonSparrow/"), Content);
		}
		~FMountGuard() { FPackageName::UnRegisterMountPoint(TEXT("/Game/ParagonSparrow/"), Content); }
	} Mount(SourceContent);
	for (const FAnimationSpec& Spec : Specs)
	{
		const FString TargetPackage = FString(ClipPackagePrefix) + Spec.Sequence;
		if (Load<UAnimSequence>(ObjectPath(TargetPackage))) { continue; }
		UAnimSequence* Source = Load<UAnimSequence>(ObjectPath(FString(SourcePrefix) + Spec.Sequence));
		if (!Source || !SameRawBones(Source->GetSkeleton(), Skeleton)) { return Fail(TEXT("source combat clip does not have exactly the current Sparrow skeleton/bind pose.")); }
		auto Observation = MakeShared<FJsonObject>();
		Observation->SetStringField(TEXT("source"), Source->GetPathName());
		Observation->SetNumberField(TEXT("length_seconds"), Source->GetPlayLength());
		TArray<TSharedPtr<FJsonValue>> SourceNotifies;
		float HitTime = Source->GetPlayLength() * Spec.HitFraction;
		FString SelectedMarker;
		for (const FAnimNotifyEvent& Event : Source->Notifies)
		{
			const FString Name = Event.Notify ? Event.Notify->GetNotifyName() : Event.NotifyName.ToString();
			auto Marker = MakeShared<FJsonObject>();
			Marker->SetStringField(TEXT("name"), Name); Marker->SetNumberField(TEXT("time"), Event.GetTime());
			SourceNotifies.Add(MakeShared<FJsonValueObject>(Marker));
			const bool bLikelyRelease = Name.Contains(TEXT("Release")) || Name.Contains(TEXT("Fire")) || Name.Contains(TEXT("Shoot"));
			if (SelectedMarker.IsEmpty() && bLikelyRelease && Event.GetTime() > 0.0f && Event.GetTime() < Source->GetPlayLength())
			{
				HitTime = Event.GetTime(); SelectedMarker = Name;
			}
		}
		Observation->SetArrayField(TEXT("notifies"), SourceNotifies);
		Observation->SetNumberField(TEXT("selected_hit_time"), HitTime);
		Observation->SetStringField(TEXT("selection"), SelectedMarker.IsEmpty() ? TEXT("initial duration fraction; visual calibration pending") : SelectedMarker);
		SourceNotificationObservations.Add(MakeShared<FJsonValueObject>(Observation));
		UAnimSequence* Copy = CopySparrowClip(Source, TargetPackage, Skeleton, Mesh);
		Copy->GetOutermost()->GetMetaData().SetValue(Copy, TEXT("AesirCompanionHitTime"), *FString::SanitizeFloat(HitTime));
		Copy->GetOutermost()->GetMetaData().SetValue(Copy, TEXT("AesirCompanionHitSource"),
			SelectedMarker.IsEmpty() ? TEXT("initial duration fraction; visual calibration pending") : *SelectedMarker);
		Copy->PostEditChange();
		FAssetRegistryModule::AssetCreated(Copy);
		if (!Save(Copy)) { return Fail(TEXT("could not save a restored local-only animation.")); }
	}
	return true;
}

bool ConfigureDefault(UBlueprint* Blueprint, const TCHAR* Name, UObject* Value, bool& bChanged)
{
	FObjectPropertyBase* Property = FindFProperty<FObjectPropertyBase>(Blueprint->GeneratedClass, Name);
	if (!Property) { return false; }
	UObject* Defaults = Blueprint->GeneratedClass->GetDefaultObject();
	UObject* Existing = Property->GetObjectPropertyValue_InContainer(Defaults);
	if (Existing && Existing != Value) { return false; }
	if (Existing != Value) { Defaults->Modify(); Property->SetObjectPropertyValue_InContainer(Defaults, Value); bChanged = true; }
	return true;
}

bool ConfigureRate(UBlueprint* Blueprint, const TCHAR* Name)
{
	const FFloatProperty* Property = FindFProperty<FFloatProperty>(Blueprint->GeneratedClass, Name);
	return Property && FMath::IsNearlyEqual(Property->GetPropertyValue_InContainer(Blueprint->GeneratedClass->GetDefaultObject()), 1.0f);
}

// The player and Sparrow share the Paragon body axes, but their limb lengths,
// accessory chains and root tracks differ. Keep Alice's joint offsets and grip.
bool BakeJourneyClips(USkeleton* Skeleton)
{
	const FString Folder = TEXT("/Game/Aesir/Animations/Companions/Alice/Exploration/AS_Alice_");
	const UAnimSequence* Idle = Load<UAnimSequence>(ObjectPath(Folder + TEXT("Relaxed")));
	const IAnimationDataModel* Base = Idle ? Idle->GetDataModel() : nullptr;
	if (!Base) return Fail(TEXT("Alice's relaxed pose is required."));
	const TSet<FName> Body = {
		TEXT("pelvis"), TEXT("spine_01"), TEXT("spine_02"), TEXT("spine_03"),
		TEXT("neck_01"), TEXT("neck_02"), TEXT("head"),
		TEXT("clavicle_l"), TEXT("upperarm_l"), TEXT("lowerarm_l"), TEXT("hand_l"),
		TEXT("clavicle_r"), TEXT("upperarm_r"), TEXT("lowerarm_r"), TEXT("hand_r"),
		TEXT("thigh_l"), TEXT("calf_l"), TEXT("foot_l"), TEXT("ball_l"),
		TEXT("thigh_r"), TEXT("calf_r"), TEXT("foot_r"), TEXT("ball_r")
	};
	TArray<FName> Bones;
	Base->GetBoneTrackNames(Bones);
	struct FSource { const TCHAR* Name; const TCHAR* Path; };
	const FSource Sources[] = {
		{TEXT("Walk"), TEXT("Locomotion/Normal/AS_SSH_Walk_F")},
		{TEXT("Jog"), TEXT("Locomotion/Normal/AS_SSH_Jog_F")},
		{TEXT("Sit"), TEXT("Actions/AS_SSH_Sit_Start")},
		{TEXT("Rest"), TEXT("Actions/AS_SSH_Sit_Loop")},
		{TEXT("Rise"), TEXT("Actions/AS_SSH_Sit_End")}
	};
	for (const FSource& Spec : Sources)
	{
		const FString Package = Folder + Spec.Name;
		if (FPackageName::DoesPackageExist(Package))
		{
			const UAnimSequence* Existing = Load<UAnimSequence>(ObjectPath(Package));
			if (!Existing || Existing->GetSkeleton() != Skeleton || Existing->HasRootMotion() ||
				!Existing->Notifies.IsEmpty()) return Fail(TEXT("Incompatible existing journey clip. Preserved."));
			continue;
		}
		const UAnimSequence* Source = Load<UAnimSequence>(ObjectPath(
			FString(TEXT("/Game/Aesir/Animations/Player/")) + Spec.Path));
		const IAnimationDataModel* Data = Source ? Source->GetDataModel() : nullptr;
		if (!Data || Data->GetNumberOfFrames() < 2 || !Data->IsValidBoneTrackName(TEXT("pelvis")))
			return Fail(TEXT("Missing player locomotion or camp animation."));
		const FName Name(*FPackageName::GetLongPackageAssetName(Package));
		UAnimSequence* Clip = NewObject<UAnimSequence>(CreatePackage(*Package), Name,
			RF_Public | RF_Standalone | RF_Transactional);
		Clip->SetSkeleton(Skeleton);
		Clip->SetPreviewMesh(Load<USkeletalMesh>(MeshPath), false);
		Clip->bForceRootLock = true;
		IAnimationDataController& Control = Clip->GetController();
		{
			IAnimationDataController::FScopedBracket Edit(Control, FText::FromName(Name), false);
			Control.InitializeModel();
			Control.SetFrameRate(Data->GetFrameRate(), false);
			Control.SetNumberOfFrames(FFrameNumber(Data->GetNumberOfFrames()), false);
			for (FName Bone : Bones)
			{
				const FTransform Neutral = Base->GetBoneTrackTransform(Bone, FFrameNumber(0));
				const bool bTransfer = Body.Contains(Bone) && Data->IsValidBoneTrackName(Bone);
				TArray<FVector> Positions, Scales;
				TArray<FQuat> Rotations;
				for (int32 Frame = 0; Frame < Data->GetNumberOfKeys(); ++Frame)
				{
					const FTransform Key = bTransfer ? Data->GetBoneTrackTransform(Bone, FFrameNumber(Frame)) : Neutral;
					FVector Position = Neutral.GetTranslation();
					if (Bone == TEXT("pelvis"))
					{
						Position = Key.GetTranslation();
						// Sparrow's feet sit 6 cm lower than the source when folded.
						Position.Z += 6.0 * (1.0 - FMath::SmoothStep(25.0, 100.0, Position.Z));
					}
					Positions.Add(Position);
					Rotations.Add(Key.GetRotation());
					Scales.Add(Neutral.GetScale3D());
				}
				if (!Control.AddBoneCurve(Bone, false) || !Control.SetBoneTrackKeys(Bone, Positions, Rotations, Scales, false))
					return Fail(TEXT("Could not transfer the journey tracks."));
			}
			Control.NotifyPopulated();
		}
		Clip->PostEditChange();
		FAssetRegistryModule::AssetCreated(Clip);
		if (!Save(Clip)) return Fail(TEXT("Could not save Alice journey clip."));
	}
	return true;
}
}
#endif

bool UAesirCompanionAnimationEditorLibrary::CreateAliceSparrowAssets()
{
#if WITH_EDITOR
	using namespace AesirCompanionAnimationEditor;
	if (GEditor && GEditor->PlayWorld) return Fail(TEXT("Stop Play before creating Sparrow assets."));
	USkeleton* Skeleton = Load<USkeleton>(SkeletonPath);
	USkeletalMesh* Mesh = Load<USkeletalMesh>(MeshPath);
	if (!Skeleton || !Mesh || Mesh->GetSkeleton() != Skeleton || !Skeleton->ContainsSlotName(SlotName))
		return Fail(TEXT("Expected Alice's Sparrow skeleton and DefaultSlot."));

	const FString Root = TEXT("/Game/Aesir/Animations/Companions/Alice/Sparrow/");
	struct FSparrowClip { const TCHAR* Name; int32 DrawFrames; };
	const FSparrowClip Clips[] = {
		{TEXT("Primary_Fire_Med"), 11}, {TEXT("Primary_Fire_Fast"), 8}, {TEXT("Primary_Fire_Slow"), 13},
		{TEXT("R_Ability_Slow_Fire"), 14}, {TEXT("R_Ability_Med_Fire"), 12},
		{TEXT("Jog_Left"), 0}, {TEXT("Jog_Right"), 0}, {TEXT("Jog_Bwd"), 0},
		{TEXT("Emote_Bow_M1"), 0}, {TEXT("Emote_BowBalance_T1"), 0}, {TEXT("Emote_Taunt_KickUpDust_M2"), 0},
		{TEXT("Emote_BowBalance_Rouge"), 0}
	};
	for (const FSparrowClip& Spec : Clips)
	{
		const FString Package = Root + TEXT("AS_Alice_") + Spec.Name;
		UAnimSequence* Clip = Load<UAnimSequence>(ObjectPath(Package));
		if (!Clip)
		{
			UAnimSequence* Source = Load<UAnimSequence>(ObjectPath(FString(SourcePrefix) + Spec.Name));
			if (FPackageName::DoesPackageExist(Package) || !Source || !SameRawBones(Source->GetSkeleton(), Skeleton))
				return Fail(TEXT("Incompatible or missing Sparrow clip, or unreadable output."));
			Clip = CopySparrowClip(Source, Package, Skeleton, Mesh);
			Clip->PostEditChange();
			FAssetRegistryModule::AssetCreated(Clip);
			if (!Save(Clip)) return Fail(TEXT("Cannot save Sparrow clip."));
		}
		if (Clip->GetSkeleton() != Skeleton || Clip->GetOutermost()->IsDirty() || !Clip->Notifies.IsEmpty())
			return Fail(TEXT("Unexpected Alice clip, preserving local edits."));
		if (!Spec.DrawFrames) continue;

		// At 30 Hz bow_string_mid snaps back between frames 0 and 1.
		const float Draw = Spec.DrawFrames / 30.f;
		const float Hit = Draw + 1.f / 30.f;
		const FString Shot = Root + TEXT("AM_Alice_") + Spec.Name;
		UAnimMontage* Montage = Load<UAnimMontage>(ObjectPath(Shot));
		const bool bCreate = !Montage;
		if (bCreate && (FPackageName::DoesPackageExist(Shot) || !CreateShotMontage(Montage, Shot, Clip, Hit, Draw)))
			return Fail(TEXT("Could not author Alice shot."));
		if (!ValidateMontage(Montage, Clip, Skeleton, Hit, Draw) || (bCreate ? !Save(Montage) : Montage->GetOutermost()->IsDirty()))
			return Fail(TEXT("Alice shot validation or save failed."));
	}
	return true;
#else
	return false;
#endif
}

bool UAesirCompanionAnimationEditorLibrary::CreateAliceDialogueAssets()
{
#if WITH_EDITOR
	using namespace AesirCompanionAnimationEditor;
	if (GEditor && GEditor->PlayWorld) return Fail(TEXT("Stop Play before baking Alice dialogue."));
	USkeleton* Skeleton = Load<USkeleton>(SkeletonPath);
	USkeletalMesh* Mesh = Load<USkeletalMesh>(MeshPath);
	const UAnimSequence* Source = Load<UAnimSequence>(ObjectPath(
		TEXT("/Game/Aesir/Animations/Companions/Alice/Sparrow/AS_Alice_Emote_BowBalance_Rouge")));
	const IAnimationDataModel* Face = Source ? Source->GetDataModel() : nullptr;
	if (!Skeleton || !Mesh || Mesh->GetSkeleton() != Skeleton || !Face || Source->GetSkeleton() != Skeleton ||
		Face->GetPlayLength() < 9.6 || !Face->IsValidBoneTrackName(TEXT("C_brow_mid")) ||
		!Face->IsValidBoneTrackName(TEXT("L_lip_corner")))
		return Fail(TEXT("Expected the full Sparrow BowBalance_Rouge face tracks."));

	// Seconds in the authored emote. Sample brows/lids separately from the
	// smile so concern and focus do not inherit a grin. Never copy the stunt.
	// Additional lift in cm in the reference mesh. Shoulder portraits
	// need clearer corners while the central lips retain the original jaw motion.
	struct FSample { double EyesStart, EyesEnd, MouthStart, MouthEnd, Strength, CornerLift; };
	const TMap<FString, FSample> Samples = {
		{TEXT("Bright"),     {2.75, 3.16, .92, 1.45, 1., .40}},
		{TEXT("Excited"),    {2.72, 3.38, 2.80, 3.46, 1., .37}},
		{TEXT("Pleased"),    {1.38, 1.94, 1.10, 1.95, .96, .26}},
		{TEXT("Concerned"),  {2.74, 3.12, .00, .30, 1., -.21}},
		{TEXT("Shy"),        {1.29, 1.96, 1.33, 1.96, .90, .16}},
		{TEXT("Teasing"),    {8.89, 9.49, 8.89, 9.49, 1., .21}},
		{TEXT("Serious"),    {8.95, 9.55, .00, .30, 1., -.12}},
		{TEXT("Thoughtful"), {.30, .82, .62, .81, .94, -.05}},
	};
	const bool bRebake = FParse::Param(FCommandLine::Get(), TEXT("AesirRebakeDialogue"));
	const FReferenceSkeleton& Ref = Mesh->GetRefSkeleton();
	const int32 FaceRoot = Ref.FindBoneIndex(TEXT("faceAttach"));
	if (FaceRoot == INDEX_NONE) return Fail(TEXT("Missing Sparrow face root."));
	auto ParentRotation = [&Ref](FName Bone)
	{
		FQuat Rotation = FQuat::Identity;
		for (int32 P = Ref.GetParentIndex(Ref.FindBoneIndex(Bone)); P >= 0; P = Ref.GetParentIndex(P))
			Rotation = Ref.GetRefBonePose()[P].GetRotation() * Rotation;
		return Rotation.GetNormalized();
	};
	TArray<FName> Tracks;
	for (int32 Index = 0; Index < Ref.GetRawBoneNum(); ++Index)
		if (Ref.BoneIsChildOf(Index, FaceRoot) && Face->IsValidBoneTrackName(Ref.GetBoneName(Index)))
			Tracks.Add(Ref.GetBoneName(Index));
	if (!Tracks.Contains(TEXT("C_brow_mid")) || !Tracks.Contains(TEXT("L_lip_corner")))
		return Fail(TEXT("The target mesh does not use the expected facial rig."));

	for (const auto& Body : AliceDialogue::Bodies)
	{
		UAnimSequence* Base = Load<UAnimSequence>(ObjectPath(
			FString(TEXT("/Game/Aesir/Animations/Companions/Alice/Exploration/AS_Alice_")) + Body.Clip));
		if (!Base || Base->GetSkeleton() != Skeleton || !Base->GetDataModel() ||
			Base->GetDataModel()->GetNumberOfFrames() < 2 || Base->HasRootMotion() || !Base->Notifies.IsEmpty())
			return Fail(TEXT("Restore Alice's in-place exploration gestures first."));
		for (const auto& Expression : AliceDialogue::Expressions)
		{
			const FSample* Sample = Samples.Find(Expression.Clip);
			if (!Sample) return Fail(TEXT("Missing face sample range."));
			const FString Package = AliceDialogue::Package(Body, Expression);
			UAnimSequence* Clip = nullptr;
			if (FPackageName::DoesPackageExist(Package))
			{
				Clip = Load<UAnimSequence>(ObjectPath(Package));
				if (!Clip || Clip->GetSkeleton() != Skeleton || Clip->HasRootMotion() || Clip->GetOutermost()->IsDirty() ||
					!Clip->Notifies.IsEmpty() || !Clip->GetDataModel() ||
					Clip->GetDataModel()->GetNumberOfKeys() != Base->GetDataModel()->GetNumberOfKeys() ||
					!FMath::IsNearlyEqual(Base->GetPlayLength(), Clip->GetPlayLength()))
					return Fail(TEXT("Incompatible existing dialogue clip. Preserved."));
				if (!bRebake) continue;
			}
			const bool bNewClip = !Clip;
			if (bNewClip) Clip = CopySparrowClip(Base, Package, Skeleton, Mesh);
			IAnimationDataController& Control = Clip->GetController();
			const IAnimationDataModel* Model = Base->GetDataModel();
			{
				IAnimationDataController::FScopedBracket Edit(Control, FText::FromString(Package), false);
				for (const FName Bone : Tracks)
				{
					const FString Label = Bone.ToString();
					const bool bUpper = Label.Contains(TEXT("brow")) || Label.Contains(TEXT("eye"));
					const bool bHasTrack = Model->IsValidBoneTrackName(Bone);
					const double Lift = Label.EndsWith(TEXT("_lip_corner")) ? 1. :
						(Label.Contains(TEXT("_lip_")) && Label.EndsWith(TEXT("_outer")) ? .45 : 0.);
					const FQuat Parent = ParentRotation(Bone);
					// The source emote smirks on one side. Mirror its left displacement
					// across the face for friendly smiles, but keep the asymmetric tease.
					const FName Left(*FString::Printf(TEXT("L%s"), *Label.Mid(1)));
					const bool bMirror = Lift > 0. && Label.StartsWith(TEXT("R_")) &&
						Sample->CornerLift > 0. && FStringView(Expression.Clip) != TEXT("Teasing") &&
						Face->IsValidBoneTrackName(Left);
					TArray<FVector> Positions, Scales;
					TArray<FQuat> Rotations;
					for (int32 Frame = 0; Frame < Model->GetNumberOfKeys(); ++Frame)
					{
						const double T = double(Frame) / Model->GetNumberOfFrames();
						const double Seconds = bUpper ? FMath::Lerp(Sample->EyesStart, Sample->EyesEnd, T)
							: FMath::Lerp(Sample->MouthStart, Sample->MouthEnd, T);
						const FTransform Pose = Face->EvaluateBoneTrackTransform(Bone,
							Face->GetFrameRate().AsFrameTime(Seconds), EAnimInterpolationType::Linear);
						FTransform Key = bHasTrack ? Model->GetBoneTrackTransform(Bone, FFrameNumber(Frame))
							: Ref.GetRefBonePose()[Ref.FindBoneIndex(Bone)];
						const FVector Neutral = Key.GetTranslation();
						const double Envelope = FMath::SmoothStep(0., .16, T) * FMath::SmoothStep(0., .20, 1. - T);
						Key.BlendWith(Pose, Sample->Strength * Envelope);
						if (bMirror)
						{
							const FVector SourceOffset = Face->EvaluateBoneTrackTransform(Left,
								Face->GetFrameRate().AsFrameTime(Seconds), EAnimInterpolationType::Linear).GetTranslation()
								- Face->GetBoneTrackTransform(Left, FFrameNumber(0)).GetTranslation();
							FVector Mirrored = ParentRotation(Left).RotateVector(SourceOffset);
							Mirrored.X *= -1.;
							Key.SetTranslation(Neutral + Parent.UnrotateVector(Mirrored) * (Sample->Strength * Envelope));
						}
						Key.AddToTranslation(Parent.UnrotateVector(FVector::UpVector) * (Lift * Sample->CornerLift * Envelope));
						Positions.Add(Key.GetTranslation());
						Rotations.Add(Key.GetRotation());
						Scales.Add(Key.GetScale3D());
					}
					if ((!Clip->GetDataModel()->IsValidBoneTrackName(Bone) && !Control.AddBoneCurve(Bone, false)) ||
						!Control.SetBoneTrackKeys(Bone, Positions, Rotations, Scales, false))
						return Fail(TEXT("Failed to bake an Alice facial track."));
				}
			}
			Clip->PostEditChange();
			if (bNewClip) FAssetRegistryModule::AssetCreated(Clip);
			if (!Save(Clip)) return Fail(TEXT("Could not save Alice dialogue clip."));
		}
	}
	return true;
#else
	return false;
#endif
}

#if WITH_EDITOR
namespace AesirCompanionAnimationEditor
{
// Sparrow faces +Y. The free arm extends along local -X and curls about +Z.
// Solve the raised pose in mesh space, then blend it into the resting local tracks.
FQuat WaveRotation(FName Bone, FQuat Rest, FQuat ShoulderParent, double Time)
{
	const double Lift = FMath::SmoothStep(.08, .67, Time) * FMath::SmoothStep(0., .62, 2.28 - Time);
	const double Pulse = FMath::Sin((Time - .68) * 2. * UE_PI / .64)
		* FMath::SmoothStep(.42, .75, Time) * FMath::SmoothStep(0., .36, 1.93 - Time);
	const FVector Upper = FVector(-.68, .53, -.50).GetSafeNormal();
	const FVector Lower = FVector(.12 * Pulse, .40, 1.).GetSafeNormal();
	const FQuat Shoulder = FRotationMatrix::MakeFromXY(-Upper, -Lower).ToQuat();
	const FQuat Elbow(FVector::UpVector, FMath::Acos(Upper.Dot(Lower)));
	FQuat Target;
	if (Bone == TEXT("upperarm_r"))
		Target = ShoulderParent.Inverse() * Shoulder;
	else if (Bone == TEXT("lowerarm_r"))
		Target = Elbow;
	else if (Bone == TEXT("hand_r"))
	{
		// Palm toward the player. The wrist follows the forearm through two arcs.
		const FVector Fingers(.32 * Pulse, .06, 1.);
		const FQuat Palm = FRotationMatrix::MakeFromXY(-Fingers, FVector(.28, 1., 0.)).ToQuat();
		Target = (Shoulder * Elbow).Inverse() * Palm;
	}
	else
	{
		const FString Name = Bone.ToString();
		if (!Name.EndsWith(TEXT("_r"))) return Rest;
		if (Name.StartsWith(TEXT("thumb_")))
		{
			if (Bone == TEXT("thumb_01_r")) return Rest;
			Target = FQuat(FVector::UpVector, -.23);
		}
		else
		{
			double Spread;
			if (Name.StartsWith(TEXT("index_"))) Spread = .09;
			else if (Name.StartsWith(TEXT("middle_"))) Spread = .02;
			else if (Name.StartsWith(TEXT("ring_"))) Spread = -.05;
			else if (Name.StartsWith(TEXT("pinky_"))) Spread = -.14;
			else return Rest;
			Target = FQuat(FVector::RightVector, Name.EndsWith(TEXT("_01_r")) ? Spread : 0.)
				* FQuat(FVector::UpVector, -.09);
		}
	}
	return FQuat::Slerp(Rest, Target, Lift).GetNormalized();
}
}
#endif

bool UAesirCompanionAnimationEditorLibrary::CreateCompanionExplorationAssets()
{
#if WITH_EDITOR
	using namespace AesirCompanionAnimationEditor;
	UAnimSequence* Idle = Load<UAnimSequence>(ObjectPath(FString(ClipPackagePrefix) + TEXT("idle")));
	USkeleton* Skeleton = Load<USkeleton>(SkeletonPath);
	UAnimBlueprint* AnimBP = Load<UAnimBlueprint>(AnimBlueprintPath);
	if (!Idle || !Skeleton || Idle->GetSkeleton() != Skeleton || !HasOutputSlot(AnimBP))
		return Fail(TEXT("Expected Sparrow idle and Alice's output slot."));

	const IAnimationDataModel* Model = Idle->GetDataModel();
	if (!Model || Model->GetNumberOfFrames() < 2) return Fail(TEXT("Missing idle source keys."));
	const FReferenceSkeleton& Ref = Skeleton->GetReferenceSkeleton();
	TArray<FName> Bones;
	Model->GetBoneTrackNames(Bones);
	TMap<FName, TArray<FTransform>> Samples;
	for (FName Name : Bones)
	{
		if (Ref.FindBoneIndex(Name) == INDEX_NONE) return Fail(TEXT("Unknown source bone."));
		Model->GetBoneTrackTransforms(Name, Samples.Add(Name));
		if (Samples[Name].Num() != Model->GetNumberOfKeys()) return Fail(TEXT("Incomplete idle track."));
	}

	// The original idle is an aiming pose. Keep the planted stance from the
	// end of Alice's landing and layer the idle breathing cycle onto it.
	const UAnimSequence* Land = Load<UAnimSequence>(ObjectPath(
		TEXT("/Game/Aesir/Animations/Companions/Alice/Retargeted/AS_Alice_Land")));
	const IAnimationDataModel* Rest = Land ? Land->GetDataModel() : nullptr;
	if (!Rest || Land->GetSkeleton() != Skeleton || Rest->GetNumberOfFrames() < 1)
		return Fail(TEXT("Missing Alice landing pose."));
	const FFrameNumber End(Rest->GetNumberOfFrames());
	for (FName Bone : Bones)
	{
		TArray<FTransform>& Keys = Samples.FindChecked(Bone);
		const FString Label = Bone.ToString();
		const bool bBreathing = Label.StartsWith(TEXT("spine_")) || Label.StartsWith(TEXT("neck_")) || Bone == TEXT("head");
		// Preserve Sparrow's grip. The retargeted clip lacks prop animation.
		if (Bone == TEXT("bow_base") || Bone == TEXT("arrow_nock") ||
			(Label.EndsWith(TEXT("_l")) && Ref.BoneIsChildOf(Ref.FindBoneIndex(Bone), Ref.FindBoneIndex(TEXT("hand_l")))))
		{
			Keys.Init(FTransform(Keys[0]), Keys.Num());
			continue;
		}
		const FTransform Pose = Rest->IsValidBoneTrackName(Bone) && !Label.StartsWith(TEXT("bow_"))
			? Rest->GetBoneTrackTransform(Bone, End) : Ref.GetRefBonePose()[Ref.FindBoneIndex(Bone)];
		const FQuat Start = Keys[0].GetRotation();
		for (FTransform& Key : Keys)
		{
			const FQuat Offset = Start.Inverse() * Key.GetRotation();
			Key = Pose;
			if (bBreathing) Key.SetRotation((Pose.GetRotation() * Offset).GetNormalized());
		}
	}

	// Time, yaw, pitch and tilt in degrees. Head leads, then neck and chest follow.
	struct FBeat { double Time, Yaw, Pitch, Tilt; };
	struct FGesture { const TCHAR* Name; TArray<FBeat> Beats; };
	const FGesture Clips[] = {
		{ TEXT("Relaxed"), {{0}, {Idle->GetPlayLength()}} },
		{ TEXT("Nod"), {{0}, {.21,0,3}, {.49,0,-17}, {.81,0,2}, {1.15}} },
		{ TEXT("Agree"), {{0}, {.18,0,4}, {.41,0,-18}, {.66,0,3}, {.88,0,-11}, {1.24,0,1}, {1.51}} },
		{ TEXT("Wave"), {{0}, {.44,4,3,-2}, {.88,2,-4,-5}, {1.53,0,1,-4}, {2.32}} },
		{ TEXT("Think"), {{0}, {.58,-12,-8,5}, {1.38,-18,-13,8}, {1.91,-14,-11,7}, {2.61,2,1}, {2.99}} },
		{ TEXT("LookAway"), {{0}, {.57,32,-4,-4}, {1.19,36,-6,-5}, {1.75,29,-3,-3}, {2.47}} },
		{ TEXT("GlanceLeft"), {{0}, {.52,-48,4,-3}, {1.44,-50,2,-2}, {2.12}} },
		{ TEXT("GlanceRight"), {{0}, {.52,48,4,3}, {1.44,50,2,2}, {2.12}} },
		{ TEXT("NodLeft"), {{0}, {.42,-36,2}, {.7,-38,-14}, {1.05,-36,1}, {1.52}} },
		{ TEXT("NodRight"), {{0}, {.42,36,2}, {.7,38,-14}, {1.05,36,1}, {1.52}} },
		{ TEXT("LookAround"), {{0}, {.74,-36,5,3}, {1.48,-41,7,2}, {2.53,29,-2,-3}, {3.33,38,3,-2}, {4.31}} }
	};
	struct FJoint { FName Name; double Share, Lag; };
	const FJoint Joints[] = {
		{TEXT("spine_03"), .19, .115}, {TEXT("neck_01"), .24, .062}, {TEXT("head"), .57, 0}
	};
	for (const FJoint& Joint : Joints)
		if (!Samples.Contains(Joint.Name)) return Fail(TEXT("Sparrow spine, neck or head track missing."));

	const FFrameRate Rate = Model->GetFrameRate();
	for (const FGesture& Clip : Clips)
	{
		const FString Name = FString(TEXT("AS_Alice_")) + Clip.Name;
		const bool bWave = FStringView(Clip.Name) == TEXT("Wave");
		const FString Package = TEXT("/Game/Aesir/Animations/Companions/Alice/Exploration/") + Name;
		if (FPackageName::DoesPackageExist(Package))
		{
			const UAnimSequence* Existing = Load<UAnimSequence>(ObjectPath(Package));
			if (!Existing || Existing->GetSkeleton() != Skeleton || Existing->HasRootMotion() ||
				!Existing->Notifies.IsEmpty()) return Fail(TEXT("Incompatible existing gesture. Preserved."));
			continue;
		}
		UAnimSequence* Sequence = NewObject<UAnimSequence>(CreatePackage(*Package), FName(*Name),
			RF_Public | RF_Standalone | RF_Transactional);
		Sequence->SetSkeleton(Skeleton);
		Sequence->SetPreviewMesh(Load<USkeletalMesh>(MeshPath), false);
		Sequence->bForceRootLock = true;
		Sequence->RootMotionRootLock = ERootMotionRootLock::AnimFirstFrame;
		const int32 Frames = FStringView(Clip.Name) == TEXT("Relaxed") ? Model->GetNumberOfFrames() : FMath::CeilToInt((Clip.Beats.Last().Time + .13) * Rate.AsDecimal());
		IAnimationDataController& Control = Sequence->GetController();
		{
			IAnimationDataController::FScopedBracket Edit(Control, FText::FromString(Name), false);
			Control.InitializeModel();
			Control.SetFrameRate(Rate, false);
			Control.SetNumberOfFrames(FFrameNumber(Frames), false);
			for (FName Bone : Bones)
			{
				const FJoint* Joint = Algo::FindBy(Joints, Bone, &FJoint::Name);
				TArray<FVector> Positions, Scales;
				TArray<FQuat> Rotations;
				const TArray<FTransform>& Keys = Samples.FindChecked(Bone);
				for (int32 Frame = 0; Frame <= Frames; ++Frame)
				{
					const int32 Index = Frame % Model->GetNumberOfFrames();
					const FTransform& Base = Keys[Index];
					FQuat Local = Base.GetRotation();
					if (Joint)
					{
						const double T = FMath::Max(0.0, Frame / Rate.AsDecimal() - Joint->Lag);
						int32 Next = 1;
						while (Next < Clip.Beats.Num() - 1 && Clip.Beats[Next].Time < T) ++Next;
						const FBeat& A = Clip.Beats[Next - 1];
						const FBeat& B = Clip.Beats[Next];
						const double Alpha = FMath::SmoothStep(A.Time, B.Time, T);
						const double Rad = Joint->Share * UE_PI / 180.0;
						// Sparrow faces mesh +Y. Rotate in component space, preserving the idle bind axes.
						const FQuat Delta = FQuat(FVector::UpVector, Rad * FMath::Lerp(A.Yaw, B.Yaw, Alpha))
							* FQuat(FVector::ForwardVector, Rad * FMath::Lerp(A.Pitch, B.Pitch, Alpha))
							* FQuat(FVector::RightVector, Rad * FMath::Lerp(A.Tilt, B.Tilt, Alpha));
						FQuat Parent = FQuat::Identity;
						for (int32 P = Ref.GetParentIndex(Ref.FindBoneIndex(Bone)); P >= 0; P = Ref.GetParentIndex(P))
						{
							const auto* Track = Samples.Find(Ref.GetBoneName(P));
							Parent = (Track ? (*Track)[Index] : Ref.GetRefBonePose()[P]).GetRotation() * Parent;
						}
						Local = (Parent.Inverse() * Delta * Parent * Local).GetNormalized();
					}
					if (bWave)
					{
						FQuat Parent = FQuat::Identity;
						if (Bone == TEXT("upperarm_r"))
						{
							for (int32 P = Ref.GetParentIndex(Ref.FindBoneIndex(Bone)); P >= 0; P = Ref.GetParentIndex(P))
							{
								const auto* Track = Samples.Find(Ref.GetBoneName(P));
								Parent = (Track ? (*Track)[Index] : Ref.GetRefBonePose()[P]).GetRotation() * Parent;
							}
						}
						Local = WaveRotation(Bone, Local, Parent, Frame / Rate.AsDecimal());
					}
					Positions.Add(Base.GetTranslation());
					Scales.Add(Base.GetScale3D());
					Rotations.Add(Local);
				}
				if (!Control.AddBoneCurve(Bone, false) || !Control.SetBoneTrackKeys(Bone, Positions, Rotations, Scales, false))
					return Fail(TEXT("Could not author Alice idle tracks."));
			}
			Control.NotifyPopulated();
		}
		Sequence->PostEditChange();
		FAssetRegistryModule::AssetCreated(Sequence);
		if (!Save(Sequence)) return Fail(TEXT("Could not save Alice exploration gesture."));
		UE_LOG(LogAesirWarden, Display, TEXT("ALICE_GESTURE_ASSET: %s length=%.3f bones=%d"),
			*Name, Sequence->GetPlayLength(), Bones.Num());
	}
	return BakeJourneyClips(Skeleton);
#else
	return false;
#endif
}

bool UAesirCompanionAnimationEditorLibrary::CreateCompanionCombatAnimationAssets(const FString& SourceProjectDirectory)
{
#if WITH_EDITOR
	using namespace AesirCompanionAnimationEditor;
	if (GEditor && GEditor->PlayWorld) { return Fail(TEXT("stop Play/Simulate before changing animation assets.")); }
	UAnimBlueprint* AnimBlueprint = Load<UAnimBlueprint>(AnimBlueprintPath);
	USkeleton* Skeleton = Load<USkeleton>(SkeletonPath);
	USkeletalMesh* Mesh = Load<USkeletalMesh>(MeshPath);
	if (!Mesh || Mesh->GetSkeleton() != Skeleton || !Skeleton || !Skeleton->ContainsSlotName(SlotName) ||
		!AnimBlueprint || AnimBlueprint->TargetSkeleton != Skeleton || !HasOutputSlot(AnimBlueprint))
	{
		return Fail(TEXT("Alice mesh/skeleton or the connected locomotion -> DefaultSlot -> Output Pose graph is incompatible."));
	}
	// Restore missing ignored dependencies before loading a public Blueprint whose
	// saved montage defaults may already refer to them in a fresh checkout.
	if (!RestoreSequences(SourceProjectDirectory, Skeleton, Mesh)) { return false; }
	UBlueprint* Companion = Load<UBlueprint>(CompanionPath);
	if (!Companion || !Companion->GeneratedClass || !Companion->GeneratedClass->IsChildOf<AAesirCompanionCharacter>())
	{
		return Fail(TEXT("Alice companion Blueprint has an incompatible native parent."));
	}
	if (Companion->GetOutermost()->IsDirty() || AnimBlueprint->GetOutermost()->IsDirty()) { return Fail(TEXT("save Alice Blueprint edits before animation setup.")); }
	const AAesirCompanionCharacter* Defaults = Cast<AAesirCompanionCharacter>(Companion->GeneratedClass->GetDefaultObject());
	if (!Defaults || !Defaults->GetMesh() || Defaults->GetMesh()->GetSkeletalMeshAsset() != Mesh)
	{
		return Fail(TEXT("real Alice defaults do not use the expected Sparrow mesh/skeleton."));
	}
	bool bDefaultsChanged = false;
	for (const FAnimationSpec& Spec : Specs)
	{
		UAnimSequence* Sequence = Load<UAnimSequence>(ObjectPath(FString(ClipPackagePrefix) + Spec.Sequence));
		const FString Package = FString(MontagePrefix) + Spec.Montage;
		UAnimMontage* Montage = Load<UAnimMontage>(ObjectPath(Package));
		const float HitTime = Sequence ? HitTimeFor(Sequence, Spec) : 0.0f;
		if (!Sequence || HitTime <= 0.0f) { return Fail(TEXT("restored animation is missing or has invalid duration.")); }
		if (Montage)
		{
			if (Montage->GetOutermost()->IsDirty() || !ValidateMontage(Montage, Sequence, Skeleton, HitTime)) { return Fail(TEXT("existing companion montage differs or has unsaved edits; preserving it.")); }
		}
		else
		{
			if (FPackageName::DoesPackageExist(Package)) { return Fail(TEXT("existing montage package cannot be loaded; preserving it.")); }
			if (!CreateShotMontage(Montage, Package, Sequence, HitTime)) return false;
			if (!ValidateMontage(Montage, Sequence, Skeleton, HitTime) || !Save(Montage)) { return Fail(TEXT("new montage validation/save failed.")); }
		}
		if (!ConfigureDefault(Companion, Spec.Property, Montage, bDefaultsChanged) || !ConfigureRate(Companion, Spec.RateProperty))
		{
			return Fail(TEXT("Alice has a custom montage/play rate or native animation properties are missing; preserving configuration."));
		}
	}
	if (bDefaultsChanged)
	{
		Companion->Modify();
		FBlueprintEditorUtils::MarkBlueprintAsModified(Companion);
		FCompilerResultsLog Results;
		FKismetEditorUtilities::CompileBlueprint(Companion, EBlueprintCompileOptions::SkipSave, &Results);
		if (Results.NumErrors || Companion->Status == BS_Error || !Save(Companion)) { return Fail(TEXT("Alice Blueprint failed compilation/save.")); }
	}
	UE_LOG(LogAesirWarden, Display, TEXT("COMPANION_ANIMATION_ASSETS_PASS: compatible Sparrow clips, montages, authoritative hit notifies and Alice defaults configured."));
	return true;
#else
	return false;
#endif
}

FString UAesirCompanionAnimationEditorLibrary::GetCompanionCombatAnimationAssetReport()
{
#if WITH_EDITOR
	using namespace AesirCompanionAnimationEditor;
	UBlueprint* Companion = Load<UBlueprint>(CompanionPath);
	UAnimBlueprint* AnimBlueprint = Load<UAnimBlueprint>(AnimBlueprintPath);
	USkeleton* Skeleton = Load<USkeleton>(SkeletonPath);
	auto Report = MakeShared<FJsonObject>();
	bool bValid = Companion && Companion->GeneratedClass && Skeleton && AnimBlueprint && HasOutputSlot(AnimBlueprint);
	Report->SetBoolField(TEXT("connected_output_slot"), HasOutputSlot(AnimBlueprint));
	Report->SetStringField(TEXT("slot"), SlotName.ToString());
	Report->SetBoolField(TEXT("gameplay_tested"), false);
	Report->SetBoolField(TEXT("source_assets_saved"), false);
	TArray<TSharedPtr<FJsonValue>> Animations;
	for (const FAnimationSpec& Spec : Specs)
	{
		const FString SequencePath = ObjectPath(FString(ClipPackagePrefix) + Spec.Sequence);
		const FString MontagePath = ObjectPath(FString(MontagePrefix) + Spec.Montage);
		UAnimSequence* Sequence = Load<UAnimSequence>(SequencePath);
		UAnimMontage* Montage = Load<UAnimMontage>(MontagePath);
		const float Length = Sequence ? Sequence->GetPlayLength() : 0.0f;
		const FObjectPropertyBase* Property = Companion && Companion->GeneratedClass ? FindFProperty<FObjectPropertyBase>(Companion->GeneratedClass, Spec.Property) : nullptr;
		const bool bConfigured = Property && Property->GetObjectPropertyValue_InContainer(Companion->GeneratedClass->GetDefaultObject()) == Montage && Montage;
		const float HitTime = Sequence ? HitTimeFor(Sequence, Spec) : 0.0f;
		bValid &= bConfigured && Sequence && Sequence->GetSkeleton() == Skeleton && ValidateMontage(Montage, Sequence, Skeleton, HitTime) && ConfigureRate(Companion, Spec.RateProperty);
		auto Item = MakeShared<FJsonObject>();
		Item->SetStringField(TEXT("sequence"), SequencePath);
		Item->SetStringField(TEXT("montage"), MontagePath);
		Item->SetNumberField(TEXT("length_seconds"), Length);
		Item->SetNumberField(TEXT("hit_seconds"), HitTime);
		Item->SetStringField(TEXT("hit_selection"), Sequence ? Sequence->GetOutermost()->GetMetaData().GetValue(Sequence, TEXT("AesirCompanionHitSource")) : FString());
		Item->SetBoolField(TEXT("configured"), bConfigured);
		Animations.Add(MakeShared<FJsonValueObject>(Item));
	}
	Report->SetArrayField(TEXT("animations"), Animations);
	if (!SourceNotificationObservations.IsEmpty()) { Report->SetArrayField(TEXT("source_notification_observations"), SourceNotificationObservations); }
	Report->SetBoolField(TEXT("valid"), bValid);
	FString Json;
	FJsonSerializer::Serialize(Report, TJsonWriterFactory<>::Create(&Json));
	return Json;
#else
	return TEXT("{\"valid\":false,\"editor_only\":true}");
#endif
}
