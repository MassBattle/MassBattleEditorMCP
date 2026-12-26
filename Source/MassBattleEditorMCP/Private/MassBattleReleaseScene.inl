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

// ModelSpace owns the source-to-unit rotation. Accumulate it into the VAT mesh once.
static TArray<FMassBattleScenePart> PartsFromSource(USimpleConstructionScript& Script)
{
	TArray<FMassBattleScenePart> Parts;
	auto Visit = [&](auto&& Self, USCS_Node* Node, FTransform Parent, int32 ParentPart, FName Bone) -> void
	{
		auto* Component = CastChecked<USceneComponent>(Node->ComponentTemplate);
		const FTransform Local = Component->GetRelativeTransform() * Parent;
		if (auto* Mesh = Cast<UMeshComponent>(Component))
		{
			auto& Part = Parts.AddDefaulted_GetRef();
			Part.Component = Mesh;
			Part.Local = Local;
			Part.ParentPart = ParentPart;
			Part.ParentBone = Bone;
		}
		const int32 Index = Parts.Num() - 1;
		for (auto* Child : Node->GetChildNodes())
		{
			if (Child->AttachToName.IsNone()) Self(Self, Child, Local, ParentPart, Bone);
			else Self(Self, Child, FTransform::Identity, Index, Child->AttachToName);
		}
	};
	Visit(Visit, Script.FindSCSNode(TEXT("ModelSpace")), FTransform::Identity, INDEX_NONE, NAME_None);
	return Parts;
}

// Interchange stores the source animation index at the end of each track UID.
// The same clip has different asset names on different skeletons.
static FFoundAnimSequences Sync(UMassBattleATTDataAsset* Data, TArray<FMassBattleScenePart>& Parts)
{
	TArray<USkeleton*> Skeletons;
	TSet<FName> Folders;
	for (const auto& Part : Parts)
	{
		auto* Skin = Cast<USkeletalMeshComponent>(Part.Component);
		auto* Mesh = Skin ? Skin->GetSkeletalMeshAsset() : nullptr;
		Skeletons.Add(Mesh ? Mesh->GetSkeleton() : nullptr);
		if (!Mesh) continue;
		if (Folders.IsEmpty()) Data->SkeletalMesh = Mesh;
		Folders.Add(FName(FPackageName::GetLongPackagePath(Mesh->GetOutermost()->GetName())));
	}
	TMap<int32, TMap<USkeleton*, UAnimSequence*>> Clips;
	for (FName Folder : Folders)
	{
		TArray<FAssetData> Assets;
		GetAssetRegistry().GetAssetsByPath(Folder, Assets);
		for (const FAssetData& Asset : Assets)
		{
			if (Asset.AssetClassPath != UAnimSequence::StaticClass()->GetClassPathName()) continue;
			auto* Sequence = CastChecked<UAnimSequence>(Asset.GetAsset());
			if (!Skeletons.Contains(Sequence->GetSkeleton())) continue;
			const auto* Import = CastChecked<UInterchangeAssetImportData>(Sequence->AssetImportData);
			FString Prefix, Index;
			Import->NodeUniqueID.Split(TEXT("_"), &Prefix, &Index, ESearchCase::CaseSensitive, ESearchDir::FromEnd);
			Clips.FindOrAdd(FCString::Atoi(*Index)).Add(Sequence->GetSkeleton(), Sequence);
		}
	}

	FFoundAnimSequences Found;
	Data->AnimSequences.Reset();
	Clips.KeySort([](int32 A, int32 B) { return A < B; });
	for (auto& Pair : Clips)
	{
		const auto& Tracks = Pair.Value;
		UAnimSequence* Sequence = nullptr;
		for (int32 I = 0; I < Parts.Num(); ++I)
		{
			auto* Track = Tracks.FindRef(Skeletons[I]);
			Parts[I].Clips.Add(Track);
			if (!Sequence) Sequence = Track;
		}
		const auto* Import = CastChecked<UInterchangeAssetImportData>(Sequence->AssetImportData);
		const FString Name = Import->GetStoredNode(Import->NodeUniqueID)->GetDisplayLabel();
		auto* Bucket = &Found.Other;
		if (Name.StartsWith(TEXT("Idle"))) Bucket = &Found.Idle;
		else if (Name.StartsWith(TEXT("Move")) || Name.StartsWith(TEXT("Push_Loop")) || Name.StartsWith(TEXT("Carry_Loop"))) Bucket = &Found.Move;
		else if (Name.StartsWith(TEXT("Attack")) || Name.StartsWith(TEXT("RTS_Fire"))) Bucket = &Found.Attack;
		else if (Name.Contains(TEXT("Death"))) Bucket = &Found.Death;
		else if (Name.Contains(TEXT("Hit"))) Bucket = &Found.Hit;
		else if (Name.Contains(TEXT("Fall"))) Bucket = &Found.Fall;
		else if (Name.Contains(TEXT("Appear"))) Bucket = &Found.Appear;
		Bucket->Add(Sequence);
		auto& Entry = Data->AnimSequences.AddDefaulted_GetRef();
		Entry.bEnabled = true;
		Entry.AnimSequence = Sequence;
	}
	return Found;
}

static void Surface(UMaterialInstanceConstant* MI,UMaterialInterface* Original,UMassBattleATTDataAsset* VAT,UTexture2D* Anim)
{
    UMaterialEditingLibrary::ClearAllMaterialInstanceParameters(MI);
    auto Texture=[&](FName Key)->UTexture*
    {
        UTexture* T=nullptr;
        Original->GetTextureParameterValue(FMaterialParameterInfo(Key),T);
        return T;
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
        Switch(TEXT("UseVAT"),true);Switch(TEXT("BoneMode"),true);Switch(TEXT("LegacyAnimData"),false);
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
