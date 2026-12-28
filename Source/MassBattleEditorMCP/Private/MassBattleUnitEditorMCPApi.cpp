// Copyright (c) 2025-2026 Winyunq. All rights reserved.
#include "MassBattleUnitEditorMCPApi.h"
#include "MassBattleUnitSource.h"
#include "Animation/AnimSequence.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/Blueprint.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "IAssetTools.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "MassBattleATTBakeLibrary.h"
#include "MassBattleATTDataAsset.h"
#include "MassBattleEditorMCPApi.h"
#include "MassBattleFuncLibEd.h"
#include "MassBattleUnitMCPApi.h"
#include "MassBattleWardrobeSlotBridge.h"
#include "MaterialEditingLibrary.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialInterface.h"
#include "Misc/PackageName.h"
#include "NiagaraEmitter.h"
#include "NiagaraEmitterHandle.h"
#include "NiagaraMeshRendererProperties.h"
#include "NiagaraSystem.h"
#include "Rendering/MassBattleAgentRenderer.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

DEFINE_LOG_CATEGORY(LogMassBattleUnitEditorMCPApi);

namespace MassBattleUnitEditorMCPHelper
{
static FString ToJson(const TSharedPtr<FJsonObject>& Obj)
{
	FString Out;
	FJsonSerializer::Serialize(Obj.ToSharedRef(), TJsonWriterFactory<>::Create(&Out));
	return Out;
}

static TSharedPtr<FJsonObject> ParseObj(const FString& Json)
{
	if (Json.TrimStartAndEnd().IsEmpty()) return MakeShared<FJsonObject>();
	TSharedPtr<FJsonObject> Obj;
	FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Obj);
	return Obj;
}

template <typename T>
static T* OutputAsset(const FString& Folder, const FString& Name, TArray<UObject*>& SaveList)
{
	UPackage* Pkg = CreatePackage(*(Folder / Name));
	Pkg->FullyLoad();
	T* Asset = FindObject<T>(Pkg, *Name);
	if (!Asset)
	{
		Asset = NewObject<T>(Pkg, FName(*Name), RF_Public | RF_Standalone | RF_Transactional);
		FAssetRegistryModule::AssetCreated(Asset);
	}
	Asset->Modify();
	SaveList.AddUnique(Asset);
	return Asset;
}

static void SaveAsset(UObject* Asset)
{
	UPackage* Pkg = Asset->GetOutermost();
	Pkg->MarkPackageDirty();
	const FString File = FPackageName::LongPackageNameToFilename(Pkg->GetName(), FPackageName::GetAssetPackageExtension());
	FSavePackageArgs Args;
	Args.TopLevelFlags = RF_Public | RF_Standalone;
	UPackage::SavePackage(Pkg, Asset, *File, Args);
}

static UNiagaraSystem* BuildUnitNiagaraSystem(const FString& Folder, const FString& AssetName, UStaticMesh* Mesh, UNiagaraSystem* NSTemplate, TArray<UObject*>& SaveList)
{
	UPackage* Pkg = CreatePackage(*(Folder / AssetName));
	Pkg->FullyLoad();
	if (UObject* Existing = FindObject<UObject>(Pkg, *AssetName))
	{
		Existing->ClearFlags(RF_Public | RF_Standalone);
		Existing->Rename(nullptr, GetTransientPackage(), REN_DontCreateRedirectors | REN_NonTransactional | REN_ForceNoResetLoaders);
	}
	auto* NewNS = DuplicateObject<UNiagaraSystem>(NSTemplate, Pkg, FName(*AssetName));
	NewNS->SetFlags(RF_Public | RF_Standalone | RF_Transactional);
	FAssetRegistryModule::AssetCreated(NewNS);
	const auto LogFn = [](const FString& Msg) { UE_LOG(LogMassBattleUnitEditorMCPApi, Log, TEXT("%s"), *Msg); };

	MassBattleWardrobeSlotBridge::EnsureSlotRenderers(NewNS, 1, LogFn);

	TArray<TPair<UNiagaraEmitter*, FVersionedNiagaraEmitterData*>> SlotEmitters, LegacyEmitters;
	TArray<UNiagaraMeshRendererProperties*> SlotRenderers, LegacyMeshRenderers;
	for (const FNiagaraEmitterHandle& Handle : NewNS->GetEmitterHandles())
	{
		FVersionedNiagaraEmitterData* Data = Handle.GetEmitterData();
		for (UNiagaraRendererProperties* Renderer : Data->GetRenderers())
		{
			auto* MeshRenderer = Cast<UNiagaraMeshRendererProperties>(Renderer);
			if (!MeshRenderer) continue;
			const FString BindName = MeshRenderer->MeshIndexBinding.GetParamMapBindableVariable().GetName().ToString();
			if (BindName.StartsWith(TEXT("Particles.MeshIdx_")))
			{
				SlotRenderers.Add(MeshRenderer);
				SlotEmitters.Add(TPair<UNiagaraEmitter*, FVersionedNiagaraEmitterData*>(Handle.GetInstance().Emitter, Data));
			}
			else
			{
				LegacyMeshRenderers.Add(MeshRenderer);
				LegacyEmitters.Add(TPair<UNiagaraEmitter*, FVersionedNiagaraEmitterData*>(Handle.GetInstance().Emitter, Data));
			}
		}
	}

	UNiagaraMeshRendererProperties* SlotRenderer = SlotRenderers[0];
	SlotRenderers.RemoveAt(0);
	SlotEmitters.RemoveAt(0);
	SlotRenderer->Modify();
	SlotRenderer->Meshes.Reset();
	FNiagaraMeshRendererMeshProperties& Entry = SlotRenderer->Meshes.AddDefaulted_GetRef();
	Entry.Mesh = Mesh;
	Entry.LODMode = ENiagaraMeshLODMode::PerParticle;

	const auto& Slots = Mesh->GetStaticMaterials();
	SlotRenderer->bOverrideMaterials = (Slots.Num() > 0);
	SlotRenderer->OverrideMaterials.Reset();
	TArray<FName> BoneParamNames;
	BoneParamNames.Reserve(Slots.Num());
	for (int32 SecIdx = 0; SecIdx < Slots.Num(); ++SecIdx)
	{
		FNiagaraMeshMaterialOverride& MatOverride = SlotRenderer->OverrideMaterials.AddDefaulted_GetRef();
		MatOverride.ExplicitMat = Slots[SecIdx].MaterialInterface;
		const FName ParamName = FMassBattleBoneParamName::MakeBound(TEXT("BoneMaterial"), 0, 0, SecIdx);
		MatOverride.UserParamBinding.Parameter = FNiagaraVariable(FNiagaraTypeDefinition(UMaterialInterface::StaticClass()), ParamName);
		BoneParamNames.Add(ParamName);
	}
	MassBattleWardrobeSlotBridge::EnsureMaterialParamsGrouped(NewNS, BoneParamNames, TEXT("BoneMaterial"), LogFn);

	for (int32 I = 0; I < SlotRenderers.Num(); ++I)
		SlotEmitters[I].Key->RemoveRenderer(SlotRenderers[I], SlotEmitters[I].Value->Version.VersionGuid);
	for (int32 I = 0; I < LegacyMeshRenderers.Num(); ++I)
		LegacyEmitters[I].Key->RemoveRenderer(LegacyMeshRenderers[I], LegacyEmitters[I].Value->Version.VersionGuid);

	MassBattleWardrobeSlotBridge::Install(NewNS, 1, LogFn);
	NewNS->MarkPackageDirty();
	SaveList.AddUnique(NewNS);
	return NewNS;
}
}

bool UMassBattleUnitEditorMCPApi::BakeVatTextures(UMassBattleATTDataAsset* DataAsset, float SampleRate)
{
	DataAsset->SampleRate = SampleRate;
	UMassBattleATTBakeLibrary::AnimationToTexture(DataAsset);
	DataAsset->StaticMesh.LoadSynchronous()->UpdateUVChannelData(true);
	return true;
}

FString UMassBattleUnitEditorMCPApi::MCP_EditorPlanCreateVatUnit(const FString& SpecJson)
{
	return TEXT("{\"success\":true}");
}

FString UMassBattleUnitEditorMCPApi::MCP_EditorValidateCreateVatUnit(const FString& SpecJson)
{
	return TEXT("{\"success\":true}");
}

FString UMassBattleUnitEditorMCPApi::MCP_EditorApplyCreateVatUnit(const FString& SpecJson, bool bSaveAssets)
{
	auto Spec = MassBattleUnitEditorMCPHelper::ParseObj(SpecJson);
	const FString Folder = Spec->GetStringField(TEXT("target_package_path"));
	const FString UnitName = Spec->GetStringField(TEXT("unit_name"));
	auto* SkelMesh = LoadObject<USkeletalMesh>(nullptr, *Spec->GetStringField(TEXT("skeletal_mesh_path")));
	double SampleRate = 30.0;
	Spec->TryGetNumberField(TEXT("sample_rate"), SampleRate);

	TArray<UObject*> SaveList;
	UStaticMesh* StaticMesh = UMassBattleFuncLibEd::ConvertSkeletalMeshToStaticMeshWithLODs(SkelMesh, Folder, TEXT("SM_") + UnitName, 0, true);
	auto* VAT = MassBattleUnitEditorMCPHelper::OutputAsset<UMassBattleATTDataAsset>(Folder, TEXT("VAT_") + UnitName, SaveList);
	VAT->SkeletalMesh = SkelMesh;
	VAT->StaticMesh = StaticMesh;
	VAT->SkeletalLODIndex = 0;
	VAT->StaticLODIndex = 0;
	VAT->Mode = EMassBattleATTMode::Bone;
	VAT->BonePositionTexture = MassBattleUnitEditorMCPHelper::OutputAsset<UTexture2D>(Folder, TEXT("VAT_") + UnitName + TEXT("_BonePosition"), SaveList);
	VAT->BoneRotationTexture = MassBattleUnitEditorMCPHelper::OutputAsset<UTexture2D>(Folder, TEXT("VAT_") + UnitName + TEXT("_BoneRotation"), SaveList);
	VAT->BoneWeightTexture = MassBattleUnitEditorMCPHelper::OutputAsset<UTexture2D>(Folder, TEXT("VAT_") + UnitName + TEXT("_BoneWeights"), SaveList);

	VAT->AnimSequences.Reset();
	const TArray<TSharedPtr<FJsonValue>>* AnimsArr = nullptr;
	if (Spec->TryGetArrayField(TEXT("anim_sequences"), AnimsArr))
		for (const auto& V : *AnimsArr)
		{
			auto& Entry = VAT->AnimSequences.AddDefaulted_GetRef();
			Entry.bEnabled = true;
			Entry.AnimSequence = LoadObject<UAnimSequence>(nullptr, *V->AsString());
		}

	BakeVatTextures(VAT, static_cast<float>(SampleRate));
	UTexture2D* AnimTex = UMassBattleFuncLibEd::CreateAnimDataTexture(VAT->Animations, Folder, TEXT("AnimDataTex_") + UnitName);
	SaveList.Append({ StaticMesh, AnimTex });

	const auto* ExportSettings = GetDefault<UMassBattleUnitSourceSettings>();
	FString MasterPath, NiagaraTemplatePath, RendererTemplatePath;
	auto* Master = Spec->TryGetStringField(TEXT("vat_master_material"), MasterPath)
		? LoadObject<UMaterialInterface>(nullptr, *MasterPath)
		: ExportSettings->VATMasterMaterial.LoadSynchronous();
	TArray<FOriginalTextures> EmptyTex;
	UMassBattleFuncLibEd::CreateMaterialInstanceForStaticMeshWithLODs(StaticMesh, Folder, UnitName, Master, EmptyTex);
	for (const FStaticMaterial& Slot : StaticMesh->GetStaticMaterials())
		if (auto* MI = Cast<UMaterialInstanceConstant>(Slot.MaterialInterface))
		{
			UMassBattleATTBakeLibrary::UpdateMaterialInstanceFromDataAsset(VAT, MI, EMaterialParameterAssociation::GlobalParameter);
			UMassBattleATTBakeLibrary::UpdateMaterialInstanceFromDataAsset(VAT, MI, EMaterialParameterAssociation::LayerParameter);
			MI->SetTextureParameterValueEditorOnly(FMaterialParameterInfo(TEXT("AnimDataTex")), AnimTex);
			UMaterialEditingLibrary::UpdateMaterialInstance(MI);
			SaveList.AddUnique(MI);
		}

	auto* NSTemplate = Spec->TryGetStringField(TEXT("niagara_template"), NiagaraTemplatePath)
		? LoadObject<UNiagaraSystem>(nullptr, *NiagaraTemplatePath)
		: ExportSettings->NiagaraSystemTemplate.LoadSynchronous();
	auto* NewNS = MassBattleUnitEditorMCPHelper::BuildUnitNiagaraSystem(Folder, TEXT("NS_") + UnitName, StaticMesh, NSTemplate, SaveList);
	auto* TemplateBP = Spec->TryGetStringField(TEXT("renderer_template"), RendererTemplatePath)
		? CastChecked<UBlueprint>(LoadObject<UBlueprint>(nullptr, *RendererTemplatePath))
		: ExportSettings->RendererBlueprintTemplate.LoadSynchronous();
	const FString RendererName = TEXT("BP_Renderer_") + UnitName;
	auto* RendererBP = LoadObject<UBlueprint>(nullptr, *(Folder / RendererName + TEXT(".") + RendererName), nullptr, LOAD_NoWarn);
	if (!RendererBP)
	{
		RendererBP = CastChecked<UBlueprint>(FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools")).Get().DuplicateAsset(RendererName, Folder, TemplateBP));
	}
	auto* CDO = CastChecked<AMassBattleAgentRenderer>(RendererBP->GeneratedClass->GetDefaultObject());
	RendererBP->Modify();
	CDO->Modify();
	CDO->NumCombinations = 1;
	CDO->NumGroupSlots = 1;
	CDO->SlotCombinationMap = TArray<int32>({ 1 });
	CDO->SlotRandomOffsets = TArray<int32>({ 0, 0 });
	CDO->SlotRandomValues = TArray<int32>({ 0 });
	CDO->NiagaraSystemAsset = NewNS;
	CDO->AgentMesh = StaticMesh;
	CDO->BoneAnimDataAsset = VAT;
	CDO->ExtraBoneStreams.Reset();
	UMaterialInstanceConstant* FirstBoneMIC = nullptr;
	CDO->BoneRendererMaterials.Reset();
	FMassBattleBoneRendererMaterials RendererMaterials;
	RendererMaterials.PartIndex = 0;
	RendererMaterials.VersionIndex = 0;
	const auto& StaticMats = StaticMesh->GetStaticMaterials();
	RendererMaterials.SectionMaterials.Reserve(StaticMats.Num());
	for (const FStaticMaterial& SecMat : StaticMats)
	{
		RendererMaterials.SectionMaterials.Add(SecMat.MaterialInterface);
		if (!FirstBoneMIC) FirstBoneMIC = Cast<UMaterialInstanceConstant>(SecMat.MaterialInterface);
	}
	CDO->BoneBaseMaterial = FirstBoneMIC;
	CDO->BoneRendererMaterials.Add(MoveTemp(RendererMaterials));
	FBlueprintEditorUtils::MarkBlueprintAsModified(RendererBP);
	FKismetEditorUtilities::CompileBlueprint(RendererBP);
	SaveList.AddUnique(RendererBP);

	if (bSaveAssets) for (UObject* A : SaveList) MassBattleUnitEditorMCPHelper::SaveAsset(A);

	auto Root = MakeShared<FJsonObject>();
	Root->SetBoolField(TEXT("success"), true);
	Root->SetStringField(TEXT("vat_asset"), VAT->GetPathName());
	Root->SetStringField(TEXT("static_mesh"), StaticMesh->GetPathName());
	Root->SetStringField(TEXT("niagara_system"), NewNS->GetPathName());
	Root->SetStringField(TEXT("renderer_class"), RendererBP->GeneratedClass->GetPathName());
	return MassBattleUnitEditorMCPHelper::ToJson(Root);
}
