#include "AesirAnimationPreview.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "Animation/Skeleton.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "DrawDebugHelpers.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/SkeletalMesh.h"
#include "Animation/SkeletalMeshActor.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "InputCoreTypes.h"
#include "NiagaraComponent.h"
#include "NiagaraFunctionLibrary.h"
#include "NiagaraSystem.h"
#if WITH_EDITOR
#include "AssetRegistry/AssetRegistryModule.h"
#include "ControlRig.h"
#include "ControlRigObjectBinding.h"
#endif

namespace
{
const TCHAR* Roles[] = {TEXT("Player"), TEXT("Boss"), TEXT("Alice")};
const TCHAR* Tips[] = {TEXT("FX_Sword_Top"), TEXT("FX_weapon_tip"), TEXT("bow_shaft_top_02")};
const TCHAR* Bases[] = {TEXT("FX_Sword_Bottom"), TEXT("FX_weapon_base"), TEXT("bow_base")};
const TCHAR* OpeningClips[] = {TEXT("Attack_A_01"), TEXT("AttackCombo7_Stage1_Complete_IP"), TEXT("RMB_Fire")};

int32 WrapIndex(int32 Value, int32 Count)
{
    return (Value % Count + Count) % Count;
}

FString ClipGroup(const FString& Name)
{
    FString Head, Tail;
    if (Name.Split(TEXT("_"), &Head, &Tail))
    {
        if (Head == TEXT("Attack") || Head == TEXT("Guard") || Head == TEXT("Hurt"))
        {
            FString Section, Rest;
            if (Tail.Split(TEXT("_"), &Section, &Rest)) Head += TEXT("_") + Section;
        }
        return Head;
    }
    return Name;
}
}

AAesirAnimationPreviewMode::AAesirAnimationPreviewMode()
{
    DefaultPawnClass = nullptr;
    HUDClass = AAesirAnimationPreviewHUD::StaticClass();
}

#if WITH_EDITOR
bool AAesirAnimationPreviewMode::BindSparrowPreview(UAnimSequence* Copy, USkeletalMesh* Mesh, UAnimSequence* BasePose)
{
    if (!Copy || !Mesh || !Mesh->GetSkeleton() || !Copy->GetSkeleton() ||
        !Copy->GetPathName().StartsWith(TEXT("/Game/Aesir/Animations/Preview/Alice/"))) return false;

    const FReferenceSkeleton& Source = Copy->GetSkeleton()->GetReferenceSkeleton();
    const FReferenceSkeleton& Target = Mesh->GetSkeleton()->GetReferenceSkeleton();
    for (int32 Bone = 0; Bone < Source.GetRawBoneNum(); ++Bone)
    {
        const int32 Index = Target.FindBoneIndex(Source.GetBoneName(Bone));
        if (Index == INDEX_NONE) return false;
        const int32 Parent = Source.GetParentIndex(Bone);
        const int32 NewParent = Target.GetParentIndex(Index);
        if ((Parent == INDEX_NONE) != (NewParent == INDEX_NONE) ||
            (Parent != INDEX_NONE && Source.GetBoneName(Parent) != Target.GetBoneName(NewParent))) return false;
    }
    Copy->Modify();
    if (BasePose) Copy->RefPoseSeq = BasePose;
    Copy->SetSkeleton(Mesh->GetSkeleton());
    // Duplicated FK controls are still bound to the source object until the next load.
    TArray<UObject*> Children;
    GetObjectsWithOuter(Copy, Children, EGetObjectsFlags::IncludeNestedObjects);
    for (UObject* Child : Children)
    {
        if (auto* Rig = Cast<UControlRig>(Child))
        {
            Rig->SetObjectBinding(MakeShared<FControlRigObjectBinding>());
            Rig->GetObjectBinding()->BindToObject(Mesh->GetSkeleton());
        }
    }
    Copy->ClearRetargetSourceAsset();
    Copy->SetPreviewMesh(Mesh);
    Copy->PostEditChange();
    return Copy->GetSkeleton() == Mesh->GetSkeleton();
}
#endif

AAesirAnimationPreviewHUD::AAesirAnimationPreviewHUD()
{
    PrimaryActorTick.bCanEverTick = true;
    PrimaryActorTick.TickGroup = TG_PrePhysics;
}

void AAesirAnimationPreviewHUD::CollectAssets()
{
#if WITH_EDITOR
    auto& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();
    auto Scan = [&](const TCHAR* Path, int32 Index, const UClass* Type)
    {
        // In standalone -game the registry may still be discovering files on frame zero.
        if (!GIsEditor || Registry.IsLoadingAssets())
            Registry.ScanPathsSynchronous({FString(Path)}, true);
        TArray<FAssetData> Files;
        Registry.GetAssetsByPath(FName(Path), Files, true);
        for (const FAssetData& File : Files)
        {
            if (File.AssetClassPath != Type->GetClassPathName()) continue;
            FString Name = File.AssetName.ToString();
            if (Index == 0 && !Name.RemoveFromStart(TEXT("AS_SSH_"))) continue;
            if (Index == 1 && !Name.RemoveFromStart(TEXT("A_GreatSwordCombatAnimationV1_"))) continue;
            if (Index == 3) Name.RemoveFromStart(TEXT("NS_"));
            auto& Items = Index == 3 ? Effects : Library[Index];
            Items.Add({Name, File.GetSoftObjectPath().ToString(), ClipGroup(Name)});
        }
    };
    Scan(TEXT("/Game/Aesir/Animations/Player"), 0, UAnimSequence::StaticClass());
    Scan(TEXT("/Game/Aesir/Animations/Enemies/Boss"), 1, UAnimSequence::StaticClass());
    Scan(TEXT("/Game/Aesir/Animations/Preview/Alice"), 2, UAnimSequence::StaticClass());
    Scan(TEXT("/Game/SlashTrail_SoftTofu/Niagara"), 3, UNiagaraSystem::StaticClass());
    for (auto& List : Library)
        List.Sort([](const FEntry& A, const FEntry& B) {return A.Name < B.Name;});
    Effects.Sort([](const FEntry& A, const FEntry& B)
    {
        auto Rank = [](const FString& S)
        {
            if (S == TEXT("SlashTrail_Basic_Loop")) return 0;
            if (S == TEXT("SlashTrail_Dark_Loop")) return 1;
            if (S == TEXT("Hit_Basic_Once")) return 2;
            return 3;
        };
        int32 AOrder = Rank(A.Name), BOrder = Rank(B.Name);
        return AOrder == BOrder ? A.Name < B.Name : AOrder < BOrder;
    });
#endif
    Effects.Insert(FEntry{TEXT("Off"), FString(), FString()}, 0);
}

void AAesirAnimationPreviewHUD::BeginPlay()
{
    Super::BeginPlay();
    for (TActorIterator<ASkeletalMeshActor> It(GetWorld()); It; ++It)
        for (int32 I = 0; I < 3; ++I)
            if (It->ActorHasTag(FName(Roles[I]))) Actors[I] = It->GetSkeletalMeshComponent();

    CollectAssets();
    for (int32 I = 0; I < 3; ++I)
    {
        if (!Actors[I].IsValid() || Library[I].IsEmpty())
        {
            Error = FString::Printf(TEXT("Missing %s assets - run setup_animation_preview.py"), Roles[I]);
            UE_LOG(LogTemp, Error, TEXT("PREVIEW %s actor=%d sequences=%d"), *Error, Actors[I].IsValid(), Library[I].Num());
            return;
        }
        Selection[I] = FMath::Max(0, Library[I].IndexOfByPredicate([I](const FEntry& E){return E.Name == OpeningClips[I];}));
        Actors[I]->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    }
    Origin = Actors[0]->GetComponentTransform();
    Camera = GetWorld()->SpawnActor<ACameraActor>();
    if (!Camera.IsValid()) return;
    auto* Lens = Camera->GetCameraComponent();
    Lens->SetConstraintAspectRatio(false);
    Lens->SetFieldOfView(47);
    Lens->PostProcessSettings.bOverride_MotionBlurAmount = true;
    Lens->PostProcessSettings.MotionBlurAmount = 0;
    Lens->PostProcessSettings.bOverride_AutoExposureMethod = true;
    Lens->PostProcessSettings.AutoExposureMethod = AEM_Manual;
    Lens->PostProcessSettings.bOverride_AutoExposureApplyPhysicalCameraExposure = true;
    Lens->PostProcessSettings.AutoExposureApplyPhysicalCameraExposure = false;
    PlayerOwner->bAutoManageActiveCameraTarget = false;
    PlayerOwner->SetViewTarget(Camera.Get());
    bReady = true;
    UE_LOG(LogTemp, Display, TEXT("PREVIEW_READY Player=%d Boss=%d Alice=%d FX=%d"),
        Library[0].Num(), Library[1].Num(), Library[2].Num(), Effects.Num()-1);
    ChooseRole(0);
}

void AAesirAnimationPreviewHUD::ChooseRole(int32 Index)
{
    Role = Index;
    for (int32 I = 0; I < 3; ++I)
    {
        Actors[I]->SetVisibility(I == Role);
        Actors[I]->SetComponentTickEnabled(I == Role);
    }
    Actors[Role]->SetWorldTransform(Origin);
    PlayClip(Selection[Role]);
}

void AAesirAnimationPreviewHUD::PlayClip(int32 Index)
{
    ClearEffect();
    auto& List = Library[Role];
    Selection[Role] = WrapIndex(Index, List.Num());
    const FEntry& Entry = List[Selection[Role]];
    auto* Seq = LoadObject<UAnimSequence>(nullptr, *Entry.Path);
    auto* Mesh = Actors[Role].Get();
    if (!Seq || Seq->GetPlayLength() <= 0 || Seq->GetSkeleton() != Mesh->GetSkeletalMeshAsset()->GetSkeleton())
    {
        Error = TEXT("Cannot preview ") + Entry.Name;
        Clip.Reset();
        UE_LOG(LogTemp, Warning, TEXT("PREVIEW %s"), *Error);
        return;
    }
    Error.Reset();
    Clip = Seq;
    Mesh->PlayAnimation(Seq, false);
    Mesh->GetSingleNodeInstance()->SetPlaying(false);
    Mesh->GetSingleNodeInstance()->SetRootMotionMode(ERootMotionMode::NoRootMotionExtraction);
    Socket = Mesh->DoesSocketExist(FName(Tips[Role])) ? Tips[Role] : TEXT("hand_r");
    Seek(0);
    UpdateCamera();
    UpdateEffect();
    UE_LOG(LogTemp, Display, TEXT("PREVIEW_CLIP %s %s length=%.3f socket=%s"), Roles[Role], *Entry.Name, Seq->GetPlayLength(), *Socket);
}

void AAesirAnimationPreviewHUD::Seek(float Time)
{
    Position = FMath::Clamp(Time, 0.f, Clip->GetPlayLength());
    Actors[Role]->SetPosition(Position, false);
}

void AAesirAnimationPreviewHUD::UpdateCamera()
{
    FVector Aim = Origin.GetLocation() + FVector(0,0,Role == 1 ? 135 : 106);
    if (bFollow && Clip.IsValid())
    {
        const auto Root = Clip->ExtractRootTrackTransform(FAnimExtractContext(double(Position)), nullptr);
        const auto Start = Clip->ExtractRootTrackTransform(FAnimExtractContext(0.0), nullptr);
        const FVector Delta = Origin.TransformVector(Root.GetLocation() - Start.GetLocation());
        Aim += FVector(Delta.X, Delta.Y, 0);
    }
    const FVector Eye = Aim + FRotator(Elevation*60, Angle, 0).Vector()*(Distance + (Role == 1 ? 115.f : 0.f));
    Camera->SetActorLocationAndRotation(Eye, (Aim-Eye).Rotation());
}

void AAesirAnimationPreviewHUD::ClearEffect()
{
    if (Effect.IsValid()) Effect->DestroyComponent();
    Effect.Reset();
}

void AAesirAnimationPreviewHUD::UpdateEffect()
{
    ClearEffect();
    if (!FX || !Clip.IsValid()) return;
    auto* System = LoadObject<UNiagaraSystem>(nullptr, *Effects[FX].Path);
    if (!System) { Error = TEXT("Cannot load ") + Effects[FX].Name; return; }
    auto* Mesh = Actors[Role].Get();
    Effect = UNiagaraFunctionLibrary::SpawnSystemAttached(System, Mesh, FName(*Socket), FVector::ZeroVector,
        FRotator::ZeroRotator, EAttachLocation::SnapToTarget, true, true);
    if (Effect.IsValid()) Effect->SetPaused(bPaused);
    UE_LOG(LogTemp, Display, TEXT("PREVIEW_FX %s active=%d"), *Effects[FX].Name, Effect.IsValid());
}

void AAesirAnimationPreviewHUD::JumpGroup(int32 Direction)
{
    const auto& L = Library[Role];
    int32 Index = Selection[Role];
    const auto& Current = L[Index].Group;
    for (int32 I = 0; I < L.Num(); ++I)
    {
        Index = WrapIndex(Index + Direction, L.Num());
        if (L[Index].Group != Current) break;
    }
    while (Index > 0 && L[Index-1].Group == L[Index].Group) --Index;
    PlayClip(Index);
}

void AAesirAnimationPreviewHUD::PairMotion()
{
    if (Role != 1) return;
    auto& List = Library[Role];
    const FString& Name = List[Selection[Role]].Name;
    FString Pair = Name.LeftChop(2) + (Name.EndsWith(TEXT("IP")) ? TEXT("RM") : TEXT("IP"));
    const int32 Index = List.IndexOfByPredicate([&](const FEntry& E) {return E.Name == Pair;});
    if (Index != INDEX_NONE) PlayClip(Index);
    else Error = TEXT("No paired IP / RM take");
}

void AAesirAnimationPreviewHUD::FindByName()
{
    auto Key = [this](FKey K) {return PlayerOwner->WasInputKeyJustPressed(K);};
    const TArray<FEntry>& List = bFindEffect ? Effects : Library[Role];
    if (Key(EKeys::Enter) || Key(EKeys::Tab))
    {
        bSearching = false;
        if (Match != INDEX_NONE && Key(EKeys::Enter))
        {
            if (bFindEffect) { FX = Match; UpdateEffect(); }
            else PlayClip(Match);
        }
        if (Effect.IsValid()) Effect->SetPaused(bPaused);
        return;
    }
    const FString Before = Query;
    if (Key(EKeys::BackSpace)) Query.LeftChopInline(1);
    if (Query.Len() < 49)
    {
        for (TCHAR Letter = 'A'; Letter <= 'Z'; ++Letter)
            if (Key(FKey(FName(*FString::Chr(Letter))))) Query.AppendChar(Letter);
        static const FKey Digits[] = { EKeys::Zero,EKeys::One,EKeys::Two,EKeys::Three,EKeys::Four,
            EKeys::Five,EKeys::Six,EKeys::Seven,EKeys::Eight,EKeys::Nine };
        for (int32 I=0; I<10; ++I)
            if (Key(Digits[I])) Query.AppendChar('0'+I);
    }
    const int32 Dir = Key(EKeys::Left) ? -1 : 1;
    if (Query == Before && !Key(EKeys::Left) && !Key(EKeys::Right)) return;
    int32 Index = Query == Before ? Match : -1;
    Match = INDEX_NONE;
    for (int32 I=0; I<List.Num(); ++I)
    {
        Index = WrapIndex(Index+Dir,List.Num());
        const FString Name = List[Index].Name.Replace(TEXT("_"),TEXT("")).Replace(TEXT("-"),TEXT(""));
        if (Query.IsEmpty() || Name.Contains(Query))
        {
            Match = Index;
            break;
        }
    }
}

void AAesirAnimationPreviewHUD::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
    if (!bReady || !PlayerOwner || !Camera.IsValid()) return;
    auto Key = [this](FKey K) {return PlayerOwner->WasInputKeyJustPressed(K);};
    auto Axis = [this](FKey Positive, FKey Negative)
    {
        return float(PlayerOwner->IsInputKeyDown(Positive)) - float(PlayerOwner->IsInputKeyDown(Negative));
    };
    if (bSearching) { FindByName(); return; }
    if (Key(EKeys::L) || Key(EKeys::V))
    {
        bShowUI = true;
        bSearching = true;
        bFindEffect = Key(EKeys::V);
        Query.Reset();
        Match = 0;
        if (Effect.IsValid()) Effect->SetPaused(true);
        return;
    }
    if (Key(EKeys::One)) ChooseRole(0);
    if (Key(EKeys::Two)) ChooseRole(1);
    if (Key(EKeys::Three)) ChooseRole(2);
    if (Key(EKeys::Right)) PlayClip(Selection[Role]+1);
    if (Key(EKeys::Left)) PlayClip(Selection[Role]-1);
    if (Key(EKeys::E)) JumpGroup(1);
    if (Key(EKeys::Q)) JumpGroup(-1);
    if (Key(EKeys::M)) PairMotion();
    if (Key(EKeys::H)) bShowUI = !bShowUI;
    if (Key(EKeys::C)) bFollow = !bFollow;
    if (Key(EKeys::T)) bDrawSockets = !bDrawSockets;
    if (Key(EKeys::Up)) Speed = FMath::Min(2.f,Speed+0.25f);
    if (Key(EKeys::Down)) Speed = FMath::Max(0.25f,Speed-0.25f);
    if (Key(EKeys::Z) || Key(EKeys::X))
    {
        FX = WrapIndex(FX + (Key(EKeys::X) ? 1 : -1), Effects.Num());
        UpdateEffect();
    }
    if (Key(EKeys::F)) UpdateEffect();
    if (Key(EKeys::R)) { bPaused = false; PlayClip(Selection[Role]); }
    if (!Clip.IsValid()) return;
    if (Key(EKeys::SpaceBar)) bPaused = !bPaused;
    if (Key(EKeys::Comma) || Key(EKeys::Period))
    {
        bPaused = true;
        const double FPS = FMath::Max(1., Clip->GetSamplingFrameRate().AsDecimal());
        const int32 Frame = FMath::RoundToInt(Position*FPS) + (Key(EKeys::Period) ? 1 : -1);
        Seek(float(Frame/FPS));
    }
    if (Effect.IsValid()) Effect->SetPaused(bPaused);
    if (!bPaused)
    {
        const float Next = Position + FMath::Min(DeltaSeconds, 0.1f)*Speed;
        if (Next >= Clip->GetPlayLength())
        {
            Seek(0);
            UpdateEffect();
        }
        else Seek(Next);
    }
    Angle += Axis(EKeys::D, EKeys::A)*DeltaSeconds*85;
    Distance = FMath::Clamp(Distance + Axis(EKeys::S,EKeys::W)*DeltaSeconds*310, 140.f, 1150.f);
    Elevation = FMath::Clamp(Elevation+Axis(EKeys::I,EKeys::K)*DeltaSeconds, -0.10f,1.2f);
    UpdateCamera();
    if (bDrawSockets)
    {
        auto* Mesh = Actors[Role].Get();
        const FVector A = Mesh->GetSocketLocation(FName(Bases[Role]));
        const FVector B = Mesh->GetSocketLocation(FName(*Socket));
        DrawDebugLine(GetWorld(), A, B, FColor::Cyan, false, 0, 0, 2);
        DrawDebugSphere(GetWorld(), B, 3, 8, FColor::Yellow, false, 0);
    }
}

void AAesirAnimationPreviewHUD::DrawHUD()
{
    Super::DrawHUD();
    if (!bShowUI || !Canvas) return;
    const float W = Canvas->SizeX, H = Canvas->SizeY;
    const float S = FMath::Clamp(FMath::Min(W/1350.f, H/740.f), .55f, 2.2f);
    const FLinearColor Gold(1.f,.72f,.32f), White(.86f,.91f,.96f), Panel(.008f,.015f,.027f,.83f);
    auto Label = [&](const FString& Text, float X, float Y, FLinearColor Tint, float Scale)
    {
        DrawText(Text,Tint,X,Y,GEngine->GetMediumFont(),S*Scale);
    };
    if (!Error.IsEmpty()) Label(Error, 24*S, H*.5f, Gold, 1.35f);
    if (!bReady) return;
    const auto& Entries = Library[Role];
    const FEntry& Entry = Entries[Selection[Role]];
    const FString Name = FString::Printf(TEXT("%s    %03d / %03d    %s"), Roles[Role], Selection[Role]+1, Entries.Num(), *Entry.Name);
    DrawRect(Panel,0,0,W,78*S);
    Label(Name,24*S,11*S,Gold,1.32f);
    const FString Time = FString::Printf(TEXT("%s   %.2fx     %.3f / %.3f s     %s     FX    %s"),
        bPaused?TEXT("PAUSED"):TEXT("PLAY"), Speed, Position, Clip.IsValid()?Clip->GetPlayLength():0.f,
        bFollow?TEXT("FOLLOW"):TEXT("FIXED"), *Effects[FX].Name);
    Label(Time,24*S,44*S,White,1.f);
    if (Clip.IsValid()) DrawRect(Gold,0,75*S,W*Position/Clip->GetPlayLength(),3*S);
    DrawRect(Panel,0,H-74*S,W,74*S);
    Label(TEXT("1 Player   2 Boss   3 Alice     Left/Right Clip     Q/E Group     M IP/RM     Space Pause     ,/. Frame     Up/Down Speed     R Replay"),22*S,H-61*S,White,.96f);
    Label(TEXT("L Find Clip    V Find FX    Z/X FX    F Trigger    T Sockets    A/D Orbit    W/S Zoom    I/K Tilt    C Follow    H Hide UI"),22*S,H-32*S,Gold,.96f);
    if (bSearching)
    {
        const auto& List = bFindEffect ? Effects : Library[Role];
        const FString Result = Match == INDEX_NONE ? TEXT("No match") : List[Match].Name;
        DrawRect(Panel,0,H-150*S,W,76*S);
        Label((bFindEffect ? TEXT("FX   ") : TEXT("CLIP   ")) + Query + TEXT("  >  ") + Result,22*S,H-142*S,Gold,1.25f);
        Label(TEXT("Type letters / digits     Left / Right results     Enter select     Tab cancel"),22*S,H-106*S,White,1.f);
    }
}
