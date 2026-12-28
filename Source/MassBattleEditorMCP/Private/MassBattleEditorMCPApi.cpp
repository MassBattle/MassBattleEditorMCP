// Copyright (c) 2025-2026 Winyunq. All rights reserved.
#include "MassBattleEditorMCPApi.h"
#include "AssetToolsModule.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Fragments/Animation.h"
#include "Fragments/LOD.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "MassBattleATTDataAsset.h"
#include "MassBattleEditorStructs.h"
#include "MassBattleFuncLibEd.h"
#include "Materials/MaterialInterface.h"
#include "Misc/PackageName.h"
#include "Modules/ModuleManager.h"
#include "NiagaraSystem.h"
#include "Rendering/MassBattleAgentRenderer.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/SavePackage.h"

DEFINE_LOG_CATEGORY(LogMassBattleEditorMCPApi);

namespace MassBattleEditorMCPHelper
{
static FString ToJson(const TSharedPtr<FJsonObject>& Obj)
{
	FString Out;
	FJsonSerializer::Serialize(Obj.ToSharedRef(), TJsonWriterFactory<>::Create(&Out));
	return Out;
}

static TSharedPtr<FJsonObject> MakeOk()
{
	auto Root = MakeShared<FJsonObject>();
	Root->SetBoolField(TEXT("success"), true);
	return Root;
}

static FString PathOf(const UObject* Obj) { return Obj ? Obj->GetPathName() : FString(); }

static void SaveAsset(UObject* Asset)
{
	UPackage* Pkg = Asset->GetOutermost();
	const FString File = FPackageName::LongPackageNameToFilename(Pkg->GetName(), FPackageName::GetAssetPackageExtension());
	FSavePackageArgs Args;
	Args.TopLevelFlags = RF_Public | RF_Standalone;
	UPackage::SavePackage(Pkg, Asset, *File, Args);
}
}

FString UMassBattleEditorMCPApi::MakeErrorJson(const FString& ErrorMessage)
{
	auto Root = MakeShared<FJsonObject>();
	Root->SetBoolField(TEXT("success"), false);
	Root->SetStringField(TEXT("error"), ErrorMessage);
	return MassBattleEditorMCPHelper::ToJson(Root);
}

FString UMassBattleEditorMCPApi::MakeSuccessJson() { return MassBattleEditorMCPHelper::ToJson(MassBattleEditorMCPHelper::MakeOk()); }

FString UMassBattleEditorMCPApi::SerializeOriginalTexturesToJson(const TArray<FOriginalTextures>& Textures)
{
	TArray<TSharedPtr<FJsonValue>> Arr;
	for (const FOriginalTextures& T : Textures)
	{
		auto Obj = MakeShared<FJsonObject>();
		Obj->SetStringField(TEXT("SlotName"), T.SlotName);
		Obj->SetBoolField(TEXT("bUseARM"), T.bUseARM);
		Obj->SetStringField(TEXT("ARM"), MassBattleEditorMCPHelper::PathOf(T.ARM));
		Obj->SetStringField(TEXT("BaseColor"), MassBattleEditorMCPHelper::PathOf(T.BaseColor));
		Obj->SetStringField(TEXT("Specular"), MassBattleEditorMCPHelper::PathOf(T.Specular));
		Obj->SetStringField(TEXT("Roughness"), MassBattleEditorMCPHelper::PathOf(T.Roughness));
		Obj->SetStringField(TEXT("Normal"), MassBattleEditorMCPHelper::PathOf(T.Normal));
		Obj->SetStringField(TEXT("Metallic"), MassBattleEditorMCPHelper::PathOf(T.Metallic));
		Obj->SetStringField(TEXT("Emissive"), MassBattleEditorMCPHelper::PathOf(T.Emissive));
		Obj->SetStringField(TEXT("Opacity"), MassBattleEditorMCPHelper::PathOf(T.Opacity));
		Obj->SetStringField(TEXT("AO"), MassBattleEditorMCPHelper::PathOf(T.AO));
		Arr.Add(MakeShared<FJsonValueObject>(Obj));
	}
	FString Out;
	FJsonSerializer::Serialize(Arr, TJsonWriterFactory<>::Create(&Out));
	return Out;
}

bool UMassBattleEditorMCPApi::ParseOriginalTexturesFromJson(const FString& JsonString, TArray<FOriginalTextures>& OutTextures)
{
	OutTextures.Empty();
	TArray<TSharedPtr<FJsonValue>> Arr;
	FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(JsonString), Arr);
	auto LoadTex = [](const FString& P) { return P.IsEmpty() ? nullptr : LoadObject<UTexture2D>(nullptr, *P); };
	for (const auto& Val : Arr)
	{
		const auto Obj = Val->AsObject();
		FOriginalTextures T;
		T.SlotName = Obj->GetStringField(TEXT("SlotName"));
		T.bUseARM = Obj->GetBoolField(TEXT("bUseARM"));
		T.ARM = LoadTex(Obj->GetStringField(TEXT("ARM")));
		T.BaseColor = LoadTex(Obj->GetStringField(TEXT("BaseColor")));
		T.Specular = LoadTex(Obj->GetStringField(TEXT("Specular")));
		T.Roughness = LoadTex(Obj->GetStringField(TEXT("Roughness")));
		T.Normal = LoadTex(Obj->GetStringField(TEXT("Normal")));
		T.Metallic = LoadTex(Obj->GetStringField(TEXT("Metallic")));
		T.Emissive = LoadTex(Obj->GetStringField(TEXT("Emissive")));
		T.Opacity = LoadTex(Obj->GetStringField(TEXT("Opacity")));
		T.AO = LoadTex(Obj->GetStringField(TEXT("AO")));
		OutTextures.Add(T);
	}
	return true;
}

FString UMassBattleEditorMCPApi::SerializeFoundAnimsToJson(const FFoundAnimSequences& Anims)
{
	auto Ser = [](const TArray<TObjectPtr<UAnimSequence>>& List)
	{
		TArray<TSharedPtr<FJsonValue>> Arr;
		for (const auto& A : List) if (A) Arr.Add(MakeShared<FJsonValueString>(A->GetPathName()));
		return Arr;
	};
	auto Root = MakeShared<FJsonObject>();
	Root->SetArrayField(TEXT("Idle"), Ser(Anims.Idle));
	Root->SetArrayField(TEXT("Move"), Ser(Anims.Move));
	Root->SetArrayField(TEXT("Fall"), Ser(Anims.Fall));
	Root->SetArrayField(TEXT("Appear"), Ser(Anims.Appear));
	Root->SetArrayField(TEXT("Attack"), Ser(Anims.Attack));
	Root->SetArrayField(TEXT("Hit"), Ser(Anims.Hit));
	Root->SetArrayField(TEXT("Death"), Ser(Anims.Death));
	Root->SetArrayField(TEXT("Other"), Ser(Anims.Other));
	return MassBattleEditorMCPHelper::ToJson(Root);
}

bool UMassBattleEditorMCPApi::ParseFoundAnimsFromJson(const FString& JsonString, FFoundAnimSequences& OutAnims)
{
	OutAnims = FFoundAnimSequences();
	TSharedPtr<FJsonObject> Root;
	FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(JsonString), Root);
	auto Parse = [&](const TCHAR* Key, TArray<TObjectPtr<UAnimSequence>>& Out)
	{
		const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
		if (Root->TryGetArrayField(Key, Arr))
			for (const auto& V : *Arr) Out.Add(LoadObject<UAnimSequence>(nullptr, *V->AsString()));
	};
	Parse(TEXT("Idle"), OutAnims.Idle);
	Parse(TEXT("Move"), OutAnims.Move);
	Parse(TEXT("Fall"), OutAnims.Fall);
	Parse(TEXT("Appear"), OutAnims.Appear);
	Parse(TEXT("Attack"), OutAnims.Attack);
	Parse(TEXT("Hit"), OutAnims.Hit);
	Parse(TEXT("Death"), OutAnims.Death);
	Parse(TEXT("Other"), OutAnims.Other);
	return true;
}

FString UMassBattleEditorMCPApi::MCP_DuplicateClassAsset(const FString& SourceClassPath, const FString& NewClassName, const FString& PackagePath)
{
	auto* SourceBP = CastChecked<UBlueprint>(LoadObject<UClass>(nullptr, *SourceClassPath)->ClassGeneratedBy);
	const FString TargetObjPath = (PackagePath / NewClassName) + TEXT(".") + NewClassName;
	UBlueprint* BP = LoadObject<UBlueprint>(nullptr, *TargetObjPath, nullptr, LOAD_NoWarn);
	if (!BP)
		BP = CastChecked<UBlueprint>(FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools")).Get().DuplicateAsset(NewClassName, PackagePath, SourceBP));
	FKismetEditorUtilities::CompileBlueprint(BP);
	auto Root = MassBattleEditorMCPHelper::MakeOk();
	Root->SetStringField(TEXT("class_path"), BP->GeneratedClass->GetPathName());
	return MassBattleEditorMCPHelper::ToJson(Root);
}

FString UMassBattleEditorMCPApi::MCP_SetClassDefaultProperties(const FString& TargetClassPath, const FString& AgentMeshPath, const FString& NiagaraSystemPath, int32 SubType, bool bSaveAssets)
{
	UClass* TargetClass = LoadObject<UClass>(nullptr, *TargetClassPath);
	UStaticMesh* Mesh = AgentMeshPath.IsEmpty() ? nullptr : LoadObject<UStaticMesh>(nullptr, *AgentMeshPath);
	UNiagaraSystem* Niagara = NiagaraSystemPath.IsEmpty() ? nullptr : LoadObject<UNiagaraSystem>(nullptr, *NiagaraSystemPath);
	UMassBattleFuncLibEd::SetClassDefaultProperties(GEditor->GetEditorWorldContext().World(), TargetClass, Mesh, Niagara, SubType);
	auto* CDO = TargetClass->GetDefaultObject<AMassBattleAgentRenderer>();
	if (bSaveAssets)
		MassBattleEditorMCPHelper::SaveAsset(Cast<UBlueprint>(TargetClass->ClassGeneratedBy) ? static_cast<UObject*>(TargetClass->ClassGeneratedBy) : TargetClass);
	auto Root = MassBattleEditorMCPHelper::MakeOk();
	Root->SetStringField(TEXT("target_class"), TargetClass->GetPathName());
	Root->SetStringField(TEXT("agent_mesh"), MassBattleEditorMCPHelper::PathOf(CDO->AgentMesh));
	Root->SetStringField(TEXT("niagara_system"), MassBattleEditorMCPHelper::PathOf(CDO->NiagaraSystemAsset));
	Root->SetNumberField(TEXT("subtype"), CDO->SubType.Index);
	Root->SetBoolField(TEXT("saved"), bSaveAssets);
	return MassBattleEditorMCPHelper::ToJson(Root);
}

FString UMassBattleEditorMCPApi::MCP_ConvertSkeletalMeshToStaticMeshWithLODs(const FString& SkeletalMeshPath, const FString& OutputPackagePath, const FString& OutputAssetName, int32 LightmapIndex, bool bGenerateLightmapUVs)
{
	UStaticMesh* Mesh = UMassBattleFuncLibEd::ConvertSkeletalMeshToStaticMeshWithLODs(
		LoadObject<USkeletalMesh>(nullptr, *SkeletalMeshPath), OutputPackagePath, OutputAssetName, LightmapIndex, bGenerateLightmapUVs);
	auto Root = MassBattleEditorMCPHelper::MakeOk();
	Root->SetStringField(TEXT("static_mesh_path"), Mesh->GetPathName());
	return MassBattleEditorMCPHelper::ToJson(Root);
}

FString UMassBattleEditorMCPApi::MCP_CreateMaterialInstanceForStaticMeshWithLODs(const FString& StaticMeshPath, const FString& PackagePath, const FString& AssetName, const FString& ParentMaterialPath, const FString& OriginalTexturesJson)
{
	TArray<FOriginalTextures> Textures;
	if (!OriginalTexturesJson.IsEmpty()) ParseOriginalTexturesFromJson(OriginalTexturesJson, Textures);
	UMassBattleFuncLibEd::CreateMaterialInstanceForStaticMeshWithLODs(
		LoadObject<UStaticMesh>(nullptr, *StaticMeshPath), PackagePath, AssetName, LoadObject<UMaterialInterface>(nullptr, *ParentMaterialPath), Textures);
	return MassBattleEditorMCPHelper::ToJson(MassBattleEditorMCPHelper::MakeOk());
}

FString UMassBattleEditorMCPApi::MCP_FindAndFillOriginalTextures(const FString& SkeletalMeshPath, const FString& SearchPath, const FString& AssetName)
{
	TArray<FOriginalTextures> Empty;
	auto Root = MassBattleEditorMCPHelper::MakeOk();
	Root->SetStringField(TEXT("original_textures_json"), SerializeOriginalTexturesToJson(
		UMassBattleFuncLibEd::FindAndFillOriginalTextures(LoadObject<USkeletalMesh>(nullptr, *SkeletalMeshPath), Empty, SearchPath, AssetName)));
	return MassBattleEditorMCPHelper::ToJson(Root);
}

FString UMassBattleEditorMCPApi::MCP_FindAndFillAnimSequences(const FString& SkeletalMeshPath, const FString& SearchPath, const FString& FileName)
{
	FFoundAnimSequences Empty;
	auto Root = MassBattleEditorMCPHelper::MakeOk();
	Root->SetStringField(TEXT("found_anims_json"), SerializeFoundAnimsToJson(
		UMassBattleFuncLibEd::FindAndFillAnimSequences(LoadObject<USkeletalMesh>(nullptr, *SkeletalMeshPath), Empty, SearchPath, FileName)));
	return MassBattleEditorMCPHelper::ToJson(Root);
}

FString UMassBattleEditorMCPApi::MCP_FindAndFillLODSettings(const FString& SkeletalMeshPath)
{
	TArray<FLODDataEd> Empty;
	TArray<TSharedPtr<FJsonValue>> Arr;
	for (const FLODDataEd& L : UMassBattleFuncLibEd::FindAndFillLODSettings(LoadObject<USkeletalMesh>(nullptr, *SkeletalMeshPath), Empty))
	{
		auto O = MakeShared<FJsonObject>();
		O->SetNumberField(TEXT("ScreenSize"), L.ScreenSize);
		O->SetNumberField(TEXT("LODIndex"), L.LODIndex);
		O->SetNumberField(TEXT("AnimBlendLevel"), L.AnimBlendLevel);
		O->SetNumberField(TEXT("Mode"), static_cast<int32>(L.Mode));
		Arr.Add(MakeShared<FJsonValueObject>(O));
	}
	auto Root = MassBattleEditorMCPHelper::MakeOk();
	Root->SetArrayField(TEXT("lod_settings"), Arr);
	return MassBattleEditorMCPHelper::ToJson(Root);
}

FString UMassBattleEditorMCPApi::MCP_CreateAnimDataTexture(const FString& AnimsInfoJson, const FString& PackagePath, const FString& AssetName)
{
	TArray<TSharedPtr<FJsonValue>> Arr;
	FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(AnimsInfoJson), Arr);
	TArray<FMassBattleATTAnimInfo> Anims;
	for (const auto& V : Arr)
	{
		FMassBattleATTAnimInfo Info;
		Info.StartFrame = V->AsObject()->GetIntegerField(TEXT("StartFrame"));
		Info.EndFrame = V->AsObject()->GetIntegerField(TEXT("EndFrame"));
		Anims.Add(Info);
	}
	UTexture2D* Tex = UMassBattleFuncLibEd::CreateAnimDataTexture(Anims, PackagePath, AssetName);
	auto Root = MassBattleEditorMCPHelper::MakeOk();
	Root->SetStringField(TEXT("texture_path"), Tex->GetPathName());
	return MassBattleEditorMCPHelper::ToJson(Root);
}

FString UMassBattleEditorMCPApi::MCP_CreateAnimsDataFromSequences(const FString& DataAssetPath, const FString& FoundAnimsJson)
{
	FFoundAnimSequences Found;
	ParseFoundAnimsFromJson(FoundAnimsJson, Found);
	const FAnimsData Result = UMassBattleFuncLibEd::CreateAnimsDataFromSequences(LoadObject<UMassBattleATTDataAsset>(nullptr, *DataAssetPath), Found);
	auto Ser = [](const FAnimData& D)
	{
		auto Vec = [](const FVector4f& V)
		{
			auto O = MakeShared<FJsonObject>();
			O->SetNumberField(TEXT("AnimIndex"), V.X);
			O->SetNumberField(TEXT("PlayLength"), V.Y);
			O->SetNumberField(TEXT("StartFrame"), V.Z);
			O->SetNumberField(TEXT("EndFrame"), V.W);
			return O;
		};
		auto O = MakeShared<FJsonObject>();
		O->SetObjectField(TEXT("Anim0"), Vec(D.Anim0));
		O->SetObjectField(TEXT("Anim1"), Vec(D.Anim1));
		O->SetObjectField(TEXT("Anim2"), Vec(D.Anim2));
		O->SetObjectField(TEXT("Anim3"), Vec(D.Anim3));
		O->SetObjectField(TEXT("Anim4"), Vec(D.Anim4));
		return O;
	};
	auto Out = MakeShared<FJsonObject>();
	Out->SetObjectField(TEXT("IdleAnimData"), Ser(Result.IdleAnimData));
	Out->SetObjectField(TEXT("MoveAnimData"), Ser(Result.MoveAnimData));
	Out->SetObjectField(TEXT("FallAnimData"), Ser(Result.FallAnimData));
	Out->SetObjectField(TEXT("AppearAnimData"), Ser(Result.AppearAnimData));
	Out->SetObjectField(TEXT("AttackAnimData"), Ser(Result.AttackAnimData));
	Out->SetObjectField(TEXT("HitAnimData"), Ser(Result.HitAnimData));
	Out->SetObjectField(TEXT("DeathAnimData"), Ser(Result.DeathAnimData));
	Out->SetObjectField(TEXT("OtherAnimData"), Ser(Result.OtherAnimData));
	auto Root = MassBattleEditorMCPHelper::MakeOk();
	Root->SetObjectField(TEXT("anims_data"), Out);
	return MassBattleEditorMCPHelper::ToJson(Root);
}

FString UMassBattleEditorMCPApi::MCP_ConvertLODSettingsToLODsData(const FString& LODSettingsJson)
{
	TArray<TSharedPtr<FJsonValue>> Arr;
	FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(LODSettingsJson), Arr);
	TArray<FLODDataEd> Settings;
	for (const auto& V : Arr)
	{
		const auto O = V->AsObject();
		FLODDataEd S;
		S.ScreenSize = O->GetNumberField(TEXT("ScreenSize"));
		S.LODIndex = O->GetIntegerField(TEXT("LODIndex"));
		S.AnimBlendLevel = O->GetIntegerField(TEXT("AnimBlendLevel"));
		S.Mode = static_cast<EVATBakeMode>(O->GetIntegerField(TEXT("Mode")));
		Settings.Add(S);
	}
	const FLODsData Result = UMassBattleFuncLibEd::ConvertLODSettingsToLODsData(Settings);
	auto Ser = [](const FLODData& D)
	{
		auto O = MakeShared<FJsonObject>();
		O->SetNumberField(TEXT("LODIndex"), D.LODIndex);
		O->SetNumberField(TEXT("ScreenSize"), D.ScreenSize);
		O->SetNumberField(TEXT("AnimBlendLevel"), D.AnimBlendLevel);
		return O;
	};
	auto Out = MakeShared<FJsonObject>();
	Out->SetObjectField(TEXT("Data0"), Ser(Result.Data0));
	Out->SetObjectField(TEXT("Data1"), Ser(Result.Data1));
	Out->SetObjectField(TEXT("Data2"), Ser(Result.Data2));
	Out->SetObjectField(TEXT("Data3"), Ser(Result.Data3));
	Out->SetObjectField(TEXT("Data4"), Ser(Result.Data4));
	auto Root = MassBattleEditorMCPHelper::MakeOk();
	Root->SetObjectField(TEXT("lods_data"), Out);
	return MassBattleEditorMCPHelper::ToJson(Root);
}

FString UMassBattleEditorMCPApi::MCP_ValidateAnimSequences(const FString& FoundAnimsJson)
{
	FFoundAnimSequences Found;
	ParseFoundAnimsFromJson(FoundAnimsJson, Found);
	auto Root = MassBattleEditorMCPHelper::MakeOk();
	Root->SetStringField(TEXT("found_anims_json"), SerializeFoundAnimsToJson(UMassBattleFuncLibEd::ValidateAnimSequences(Found)));
	return MassBattleEditorMCPHelper::ToJson(Root);
}

FString UMassBattleEditorMCPApi::MCP_RenameSkeletalMesh(const FString& SkeletalMeshPath, const FString& OriginalTexturesJson, const FString& AssetName)
{
	TArray<FOriginalTextures> Textures;
	ParseOriginalTexturesFromJson(OriginalTexturesJson, Textures);
	UMassBattleFuncLibEd::RenameSkeletalMesh(LoadObject<USkeletalMesh>(nullptr, *SkeletalMeshPath), Textures, AssetName);
	return MassBattleEditorMCPHelper::ToJson(MassBattleEditorMCPHelper::MakeOk());
}

FString UMassBattleEditorMCPApi::MCP_RenameOriginalTextures(const FString& OriginalTexturesJson, const FString& AssetName)
{
	TArray<FOriginalTextures> Textures;
	ParseOriginalTexturesFromJson(OriginalTexturesJson, Textures);
	UMassBattleFuncLibEd::RenameOriginalTextures(Textures, AssetName);
	return MassBattleEditorMCPHelper::ToJson(MassBattleEditorMCPHelper::MakeOk());
}

FString UMassBattleEditorMCPApi::MCP_RenameAnimSequences(const FString& FoundAnimsJson, const FString& AssetName)
{
	FFoundAnimSequences Found;
	ParseFoundAnimsFromJson(FoundAnimsJson, Found);
	UMassBattleFuncLibEd::RenameAnimSequences(Found, AssetName);
	return MassBattleEditorMCPHelper::ToJson(MassBattleEditorMCPHelper::MakeOk());
}

FString UMassBattleEditorMCPApi::MCP_SanitizeForPath(const FString& InString)
{
	return UMassBattleFuncLibEd::SanitizeForPath(InString);
}

FString UMassBattleEditorMCPApi::MCP_GetApiStatus()
{
	auto Root = MassBattleEditorMCPHelper::MakeOk();
	Root->SetStringField(TEXT("api_name"), TEXT("MassBattleEditorMCPApi"));
	return MassBattleEditorMCPHelper::ToJson(Root);
}
