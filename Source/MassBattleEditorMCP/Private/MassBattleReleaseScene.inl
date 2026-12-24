// Full release export. Every mesh and clip comes from the current BP scene.
namespace ReleaseScene
{
template<typename T>
static T* Output(const FString& Folder,const FString& Name,TArray<UObject*>& Save)
{
    const FString PackageName=Folder/Name;
    UPackage* Package=CreatePackage(*PackageName);
    Package->FullyLoad();
    T* Asset=FindObject<T>(Package,*Name);
    if(!Asset)
    {
        Asset=NewObject<T>(Package,FName(*Name),RF_Public|RF_Standalone|RF_Transactional);
        FAssetRegistryModule::AssetCreated(Asset);
    }
    Asset->Modify();
    Save.AddUnique(Asset);
    return Asset;
}

static bool ReadNames(const FString& Filename,TArray<FString>& Names)
{
    TUniquePtr<FArchive> File(IFileManager::Get().CreateFileReader(*Filename));
    if(!File || File->TotalSize()<20) return false;
    uint32 Header[5];File->Serialize(Header,sizeof(Header));
    if(Header[0]!=0x46546c67 || Header[4]!=0x4e4f534a || Header[3]>File->TotalSize()-20 || Header[3]>64*1024*1024) return false;
    TArray<ANSICHAR> Text;Text.SetNumZeroed(Header[3]+1);
    File->Serialize(Text.GetData(),Header[3]);
    TSharedPtr<FJsonObject> Doc=ParseObject(UTF8_TO_TCHAR(Text.GetData()));
    if(!Doc)return false;
    const TArray<TSharedPtr<FJsonValue>>* List=nullptr;
    if(Doc->TryGetArrayField(TEXT("animations"),List))
        for(auto& Item:*List) Names.Add(Item->AsObject()->GetStringField(TEXT("name")));
    return true;
}

static bool Sync(UMassBattleATTDataAsset* Data,TArray<FMassBattleScenePart>& Parts,
    FFoundAnimSequences& Found,TArray<FString>& Selected,FString& Error)
{
    TSet<FString> Folders;
    TArray<USkeleton*> Skeletons;
    Data->AnimSequences.Reset();
    Data->SkeletalMesh.Reset();
    for(auto& P:Parts)
    {
        auto* C=Cast<USkeletalMeshComponent>(P.Component);
        USkeletalMesh* SK=C?C->GetSkeletalMeshAsset():nullptr;
        Skeletons.Add(SK?SK->GetSkeleton():nullptr);
        if(SK)
        {
            if(Data->SkeletalMesh.IsNull())Data->SkeletalMesh=SK;
            Folders.Add(FPackageName::GetLongPackagePath(SK->GetOutermost()->GetName()));
        }
    }
    if(Folders.IsEmpty())return true;
    TArray<FString> Names;
    TArray<TMap<int32,UAnimSequence*>> Streams;Streams.SetNum(Parts.Num());
    auto& Registry=FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
    for(const FString& Folder:Folders)
    {
        TArray<FAssetData> Assets;
        Registry.GetAssetsByPath(FName(*Folder),Assets,false);
        for(const FAssetData& AD:Assets)
        {
            if(AD.AssetClassPath!=UAnimSequence::StaticClass()->GetClassPathName())continue;
            UAnimSequence* Seq=Cast<UAnimSequence>(AD.GetAsset());
            if(!Seq || !Skeletons.Contains(Seq->GetSkeleton()))continue;
            UAssetImportData* Import=Seq->AssetImportData;
            auto* Property=Import?FindFProperty<FStrProperty>(Import->GetClass(),TEXT("NodeUniqueID")):nullptr;
            if(!Property)continue;
            FString UID=Property->GetPropertyValue_InContainer(Import),Prefix,Index;
            if(!UID.Split(TEXT("_"),&Prefix,&Index,ESearchCase::CaseSensitive,ESearchDir::FromEnd) || !Index.IsNumeric())continue;
            if(Names.IsEmpty() && !ReadNames(Import->GetFirstFilename(),Names))
            {Error=TEXT("Cannot read source GLB animation names: ")+Import->GetFirstFilename();return false;}
            const int32 ID=FCString::Atoi(*Index);
            if(!Names.IsValidIndex(ID)){Error=TEXT("Unknown GLB animation index: ")+UID;return false;}
            for(int32 I=0; I<Parts.Num(); ++I)if(Skeletons[I]==Seq->GetSkeleton())Streams[I].Add(ID,Seq);
        }
    }
    const FString Shield=TEXT("RTS_ShieldCrew_");
    const bool ShieldOnly=Names.ContainsByPredicate([&](const FString& N){return N.StartsWith(Shield);});
    TArray<int32> Order;
    for(int32 ID=0;ID<Names.Num();++ID)
    {
        if(ShieldOnly && !Names[ID].StartsWith(Shield))continue;
        Order.Add(ID);
    }
    // Put the canonical idle at index zero even for consumers with no bucket selected.
    auto Priority=[&](int32 ID)
    {
        FString N=Names[ID];N.RemoveFromStart(Shield);
        return N==TEXT("Idle") || N==TEXT("Stand") || N==TEXT("Propeller_Idle_Visual") ? 0 : 1;
    };
    Order.StableSort([&](int32 A,int32 B){return Priority(A)<Priority(B);});
    for(int32 ID:Order)
    {
        UAnimSequence* Representative=nullptr;
        bool Complete=true;
        for(int32 I=0;I<Parts.Num();++I)
        {
            UAnimSequence* Seq=Streams[I].FindRef(ID);
            if(Seq && !Representative) Representative=Seq;
            if(ShieldOnly && Skeletons[I] && Skeletons[I]->GetReferenceSkeleton().GetBoneName(0).ToString().StartsWith(TEXT("Crew")) && !Seq) Complete=false;
        }
        if(!Complete || !Representative)continue;
        for(int32 I=0;I<Parts.Num();++I)Parts[I].Clips.Add(Streams[I].FindRef(ID));
        FMassBattleATTAnimSequenceInfo Info;
        Info.bEnabled=true;Info.AnimSequence=Representative;
        Data->AnimSequences.Add(Info);
        Selected.Add(Names[ID]);
        FString N=Names[ID];N.RemoveFromStart(Shield);
        auto* Bucket=&Found.Other;
        if(N.Contains(TEXT("Idle")) || N.StartsWith(TEXT("Stand")))Bucket=&Found.Idle;
        else if(N.Contains(TEXT("Push_Loop")) || N.Contains(TEXT("Walk")) || N.Contains(TEXT("Move")) || N.Contains(TEXT("Carry_Loop")) || N.Contains(TEXT("Propeller_Loop")))Bucket=&Found.Move;
        else if(N.Contains(TEXT("Attack")) || N.StartsWith(TEXT("Fire")))Bucket=&Found.Attack;
        else if(N.Contains(TEXT("Death")))Bucket=&Found.Death;
        else if(N.Contains(TEXT("Hit")))Bucket=&Found.Hit;
        else if(N.Contains(TEXT("Fall")))Bucket=&Found.Fall;
        else if(N.Contains(TEXT("Appear")))Bucket=&Found.Appear;
        Bucket->Add(Representative);
    }
    if(ShieldOnly && (Found.Idle.IsEmpty()||Found.Move.IsEmpty()||Found.Attack.IsEmpty()))
    { Error=TEXT("Missing synchronized ShieldCrew idle/move/attack");return false; }
    if(Selected.Num()>40){Error=TEXT("Animation index texture has only 40 entries");return false;}
    if(Found.Idle.IsEmpty() && !Data->AnimSequences.IsEmpty())Found.Idle.Add(Data->AnimSequences[0].AnimSequence);
    return true;
}

static void Surface(UMaterialInstanceConstant* MI,UMaterialInterface* Original,UMassBattleATTDataAsset* VAT,UTexture2D* Anim,bool Animated)
{
    UMaterialEditingLibrary::ClearAllMaterialInstanceParameters(MI);
    UMaterialInstance* Src=Cast<UMaterialInstance>(Original);
    auto Texture=[&](FName Key)->UTexture*
    {
        UTexture* T=nullptr;
        if(Src && Src->GetTextureParameterValue(FMaterialParameterInfo(Key),T) && T && T->GetPathName().StartsWith(TEXT("/Game/UnitSource/")))return T;
        return nullptr;
    };
    UTexture* Color=Texture(TEXT("BaseColorTexture"));
    UTexture* Normal=Texture(TEXT("NormalTexture"));
    UTexture* ARM=Texture(TEXT("MetallicRoughnessTexture"));
    UTexture* AO=Texture(TEXT("OcclusionTexture"));
    FLinearColor Tint=FLinearColor::White;
    Original->GetVectorParameterValue(FMaterialParameterInfo(TEXT("BaseColorFactor")),Tint);
    for(auto Assoc:{EMaterialParameterAssociation::GlobalParameter,EMaterialParameterAssociation::LayerParameter})
    {
        auto Param=[Assoc](FName N){return FMaterialParameterInfo(N,Assoc,Assoc==EMaterialParameterAssociation::LayerParameter?0:INDEX_NONE);};
        auto Switch=[&](FName N,bool V){MI->SetStaticSwitchParameterValueEditorOnly(Param(N),V);};
        UMassBattleATTBakeLibrary::UpdateMaterialInstanceFromDataAsset(VAT,MI,Assoc);
        Switch(TEXT("UseVAT"),Animated);Switch(TEXT("BoneMode"),true);Switch(TEXT("LegacyAnimData"),false);
        Switch(TEXT("UseColorTex"),Color!=nullptr);Switch(TEXT("UseNormalTex"),Normal!=nullptr);
        Switch(TEXT("UseARMTex"),ARM!=nullptr);Switch(TEXT("UseAOTex"),AO && AO!=ARM);
        Switch(TEXT("UseTeamColorTint"),false);
        MI->SetVectorParameterValueEditorOnly(Param(TEXT("Color")),Tint);
        if(Color)MI->SetTextureParameterValueEditorOnly(Param(TEXT("BaseColorTex")),Color);
        if(Normal)MI->SetTextureParameterValueEditorOnly(Param(TEXT("NormalTex")),Normal);
        if(ARM)MI->SetTextureParameterValueEditorOnly(Param(TEXT("ARMTex")),ARM);
        if(AO)MI->SetTextureParameterValueEditorOnly(Param(TEXT("AOTex")),AO);
        MI->SetTextureParameterValueEditorOnly(Param(TEXT("AnimDataTex")),Anim);
        MI->SetScalarParameterValueEditorOnly(Param(TEXT("NumFrames")),VAT->NumFrames);
        for(const auto& Pair:TArray<TPair<FName,FName>>{{TEXT("MetallicFactor"),TEXT("Metallic")},{TEXT("RoughnessFactor"),TEXT("Roughness")},{TEXT("SpecularFactor"),TEXT("Specular")},{TEXT("OcclusionStrength"),TEXT("AO")}})
        {
            float V=1;
            if(Original->GetScalarParameterValue(FMaterialParameterInfo(Pair.Key),V))
                MI->SetScalarParameterValueEditorOnly(Param(Pair.Value),Pair.Key==TEXT("SpecularFactor")?V*.5f:V);
        }
    }
    MI->UpdateStaticPermutation(); MI->PostEditChange();
}
}
