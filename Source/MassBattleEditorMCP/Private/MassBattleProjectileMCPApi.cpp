// Copyright (c) 2025-2026 Winyunq. All rights reserved.
#include "MassBattleProjectileMCPApi.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "DataAssets/MassBattleProjectileConfigDataAsset.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Factories/DataAssetFactory.h"
#include "IAssetTools.h"
#include "JsonObjectConverter.h"
#include "Misc/PackageName.h"
#include "ObjectTools.h"
#include "PropertyPathHelpers.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/UnrealType.h"

DEFINE_LOG_CATEGORY(LogMassBattleProjectileMCPApi);

namespace MassBattleProjectileMCP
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

static TSharedPtr<FJsonObject> ParseObj(const FString& Json)
{
	if (Json.TrimStartAndEnd().IsEmpty()) return MakeShared<FJsonObject>();
	TSharedPtr<FJsonObject> Obj;
	FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Obj);
	return Obj;
}

static FString NormPath(FString Path)
{
	Path.TrimStartAndEndInline();
	if (Path.StartsWith(TEXT("/")) && !Path.Contains(TEXT(".")))
		Path += TEXT(".") + FPackageName::GetLongPackageAssetName(Path);
	return Path;
}

static UMassBattleProjectileConfigDataAsset* LoadProj(const FString& Path)
{
	const FString P = NormPath(Path);
	UObject* Obj = FSoftObjectPath(P).TryLoad();
	return CastChecked<UMassBattleProjectileConfigDataAsset>(Obj ? Obj : LoadObject<UObject>(nullptr, *P));
}

static void SaveAsset(UObject* Asset)
{
	UPackage* Pkg = Asset->GetOutermost();
	const FString File = FPackageName::LongPackageNameToFilename(Pkg->GetName(), FPackageName::GetAssetPackageExtension());
	FSavePackageArgs Args;
	Args.TopLevelFlags = RF_Public | RF_Standalone;
	UPackage::SavePackage(Pkg, Asset, *File, Args);
}

static FProperty* ResolvePath(UObject* Object, const FString& Path, void*& OutPtr)
{
	TArray<FString> Parts;
	Path.ParseIntoArray(Parts, TEXT("."), false);
	for (int32 I = Parts.Num() - 1; I > 0; --I)
		if (Parts[I].IsNumeric()) { Parts[I - 1] += TEXT("[") + Parts[I] + TEXT("]"); Parts.RemoveAt(I); }
	FCachedPropertyPath Native(FString::Join(Parts, TEXT(".")));
	Native.Resolve(Object);
	FProperty* Field = nullptr;
	for (int32 I = 0; I < Native.GetNumSegments(); ++I)
	{
		const auto& Seg = Native.GetSegment(I);
		Field = CastField<FProperty>(Seg.GetField().ToField());
		if (Seg.GetArrayIndex() != INDEX_NONE) Field = CastField<FArrayProperty>(Field)->Inner;
	}
	OutPtr = Native.GetCachedAddress();
	return Field;
}

static void ApplyObj(UObject* Target, const TSharedPtr<FJsonObject>& Obj, const FString& Prefix = TEXT(""))
{
	for (const auto& Pair : Obj->Values)
	{
		const FString Path = Prefix.IsEmpty() ? FString(Pair.Key) : (Prefix + TEXT(".") + Pair.Key);
		void* Ptr = nullptr;
		FProperty* Prop = ResolvePath(Target, Path, Ptr);
		const auto* SP = CastField<FStructProperty>(Prop);
		const bool bRecurse = Pair.Value->Type == EJson::Object && SP
			&& !SP->Struct->GetName().StartsWith(TEXT("Vector")) && !SP->Struct->GetName().StartsWith(TEXT("Rotator"))
			&& !SP->Struct->GetName().StartsWith(TEXT("Quat")) && !SP->Struct->GetName().StartsWith(TEXT("Transform"));
		if (bRecurse) ApplyObj(Target, Pair.Value->AsObject(), Path);
		else FJsonObjectConverter::JsonValueToUProperty(Pair.Value, Prop, Ptr);
	}
}

static TSharedPtr<FJsonValue> PropToJson(FProperty* Prop, const void* Ptr, int32 Depth)
{
	if (Prop->IsA<FBoolProperty>() || Prop->IsA<FNumericProperty>() || Prop->IsA<FEnumProperty>()
		|| Prop->IsA<FStrProperty>() || Prop->IsA<FTextProperty>() || Prop->IsA<FNameProperty>())
		return FJsonObjectConverter::UPropertyToJsonValue(Prop, Ptr);
	if (auto* SO = CastField<FSoftObjectProperty>(Prop)) return MakeShared<FJsonValueString>(SO->GetPropertyValue(Ptr).ToString());
	if (auto* SC = CastField<FSoftClassProperty>(Prop)) return MakeShared<FJsonValueString>(SC->GetPropertyValue(Ptr).ToString());
	if (auto* OP = CastField<FObjectPropertyBase>(Prop)) { UObject* O = OP->GetObjectPropertyValue(Ptr); return MakeShared<FJsonValueString>(O ? O->GetPathName() : FString()); }
	if (auto* SP = CastField<FStructProperty>(Prop))
	{
		if (Depth <= 0) { FString T; Prop->ExportTextItem_Direct(T, Ptr, nullptr, nullptr, PPF_None); return MakeShared<FJsonValueString>(T); }
		auto Obj = MakeShared<FJsonObject>();
		for (TFieldIterator<FProperty> It(SP->Struct); It; ++It)
			Obj->SetField(It->GetName(), PropToJson(*It, It->ContainerPtrToValuePtr<void>(Ptr), Depth - 1));
		return MakeShared<FJsonValueObject>(Obj);
	}
	if (auto* AP = CastField<FArrayProperty>(Prop))
	{
		FScriptArrayHelper H(AP, Ptr);
		TArray<TSharedPtr<FJsonValue>> Arr;
		for (int32 I = 0; I < H.Num(); ++I) Arr.Add(PropToJson(AP->Inner, H.GetRawPtr(I), Depth - 1));
		return MakeShared<FJsonValueArray>(Arr);
	}
	FString T;
	Prop->ExportTextItem_Direct(T, Ptr, nullptr, nullptr, PPF_None);
	return MakeShared<FJsonValueString>(T);
}

static void AddSchema(TArray<TSharedPtr<FJsonValue>>& Out, UStruct* Struct, const FString& Prefix, int32 Depth)
{
	for (TFieldIterator<FProperty> It(Struct); It; ++It)
	{
		const FString Path = Prefix.IsEmpty() ? It->GetName() : Prefix + TEXT(".") + It->GetName();
		auto Item = MakeShared<FJsonObject>();
		Item->SetStringField(TEXT("name"), It->GetName());
		Item->SetStringField(TEXT("path"), Path);
		Item->SetStringField(TEXT("type"), It->GetCPPType());
		Out.Add(MakeShared<FJsonValueObject>(Item));
		if (Depth > 0) if (auto* S = CastField<FStructProperty>(*It)) AddSchema(Out, S->Struct, Path, Depth - 1);
	}
}
} // namespace MassBattleProjectileMCP


FString UMassBattleProjectileMCPApi::MCP_ProjectileGetApiStatus()
{
	auto Root = MassBattleProjectileMCP::MakeOk();
	Root->SetStringField(TEXT("api_name"), TEXT("MassBattleProjectileMCPApi"));
	Root->SetStringField(TEXT("asset_class"), UMassBattleProjectileConfigDataAsset::StaticClass()->GetPathName());
	return MassBattleProjectileMCP::ToJson(Root);
}

FString UMassBattleProjectileMCPApi::MCP_ProjectileList(const FString& OptionsJson)
{
	auto Opt = MassBattleProjectileMCP::ParseObj(OptionsJson);
	FString Query;
	Opt->TryGetStringField(TEXT("query"), Query);
	Query = Query.ToLower();
	double Limit = 200.0;
	Opt->TryGetNumberField(TEXT("limit"), Limit);

	IAssetRegistry& Reg = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
	FARFilter Filter;
	Filter.bRecursivePaths = true;
	Filter.bRecursiveClasses = true;
	Filter.PackagePaths.Add(FName(TEXT("/Game")));
	Filter.ClassPaths.Add(UMassBattleProjectileConfigDataAsset::StaticClass()->GetClassPathName());
	TArray<FAssetData> Assets;
	Reg.GetAssets(Filter, Assets);

	TArray<TSharedPtr<FJsonValue>> Items;
	for (const FAssetData& A : Assets)
	{
		const FString Path = A.GetObjectPathString();
		if (!Query.IsEmpty() && !Path.ToLower().Contains(Query)) continue;
		if (Items.Num() >= static_cast<int32>(Limit)) break;
		auto Item = MakeShared<FJsonObject>();
		Item->SetStringField(TEXT("name"), A.AssetName.ToString());
		Item->SetStringField(TEXT("path"), Path);
		Items.Add(MakeShared<FJsonValueObject>(Item));
	}
	auto Root = MassBattleProjectileMCP::MakeOk();
	Root->SetNumberField(TEXT("count"), Items.Num());
	Root->SetArrayField(TEXT("projectiles"), Items);
	return MassBattleProjectileMCP::ToJson(Root);
}

FString UMassBattleProjectileMCPApi::MCP_ProjectileQuery(const FString& QueryJson)
{
	return MCP_ProjectileList(QueryJson);
}

FString UMassBattleProjectileMCPApi::MCP_ProjectileGet(const FString& ProjectilePath, const FString& OptionsJson)
{
	auto* Asset = MassBattleProjectileMCP::LoadProj(ProjectilePath);
	auto Data = MakeShared<FJsonObject>();
	for (TFieldIterator<FProperty> It(Asset->GetClass()); It; ++It)
		Data->SetField(It->GetName(), MassBattleProjectileMCP::PropToJson(*It, It->ContainerPtrToValuePtr<void>(Asset), 6));
	auto Root = MassBattleProjectileMCP::MakeOk();
	Root->SetStringField(TEXT("asset_path"), Asset->GetPathName());
	Root->SetObjectField(TEXT("Data"), Data);
	return MassBattleProjectileMCP::ToJson(Root);
}

FString UMassBattleProjectileMCPApi::MCP_ProjectileGetSchema(const FString& OptionsJson)
{
	auto Opt = MassBattleProjectileMCP::ParseObj(OptionsJson);
	double Depth = 5.0;
	Opt->TryGetNumberField(TEXT("depth"), Depth);
	TArray<TSharedPtr<FJsonValue>> Fields;
	MassBattleProjectileMCP::AddSchema(Fields, UMassBattleProjectileConfigDataAsset::StaticClass(), TEXT(""), static_cast<int32>(Depth));
	auto Root = MassBattleProjectileMCP::MakeOk();
	Root->SetStringField(TEXT("class"), UMassBattleProjectileConfigDataAsset::StaticClass()->GetPathName());
	Root->SetArrayField(TEXT("fields"), Fields);
	return MassBattleProjectileMCP::ToJson(Root);
}

FString UMassBattleProjectileMCPApi::MCP_ProjectileWrite(const FString& ProjectilePath, const FString& PatchJson, bool bSaveAssets)
{
	auto* Asset = MassBattleProjectileMCP::LoadProj(ProjectilePath);
	auto Patch = MassBattleProjectileMCP::ParseObj(PatchJson);
	const TSharedPtr<FJsonObject>* DataPtr = nullptr;
	Asset->Modify();
	MassBattleProjectileMCP::ApplyObj(Asset, Patch->TryGetObjectField(TEXT("Data"), DataPtr) ? *DataPtr : Patch);
	if (bSaveAssets) MassBattleProjectileMCP::SaveAsset(Asset);
	auto Root = MassBattleProjectileMCP::MakeOk();
	Root->SetStringField(TEXT("asset_path"), Asset->GetPathName());
	Root->SetBoolField(TEXT("saved"), bSaveAssets);
	return MassBattleProjectileMCP::ToJson(Root);
}

FString UMassBattleProjectileMCPApi::MCP_ProjectileCreate(const FString& CreateSpecJson, bool bSaveAssets)
{
	auto Spec = MassBattleProjectileMCP::ParseObj(CreateSpecJson);
	const FString PackagePath = Spec->GetStringField(TEXT("package_path"));
	const FString AssetName = Spec->GetStringField(TEXT("asset_name"));
	IAssetTools& Tools = FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools")).Get();
	UMassBattleProjectileConfigDataAsset* NewAsset = nullptr;
	FString TemplatePath;
	if (Spec->TryGetStringField(TEXT("template_projectile"), TemplatePath) && !TemplatePath.IsEmpty())
		NewAsset = CastChecked<UMassBattleProjectileConfigDataAsset>(Tools.DuplicateAsset(AssetName, PackagePath, MassBattleProjectileMCP::LoadProj(TemplatePath)));
	else
	{
		UDataAssetFactory* Factory = NewObject<UDataAssetFactory>();
		Factory->DataAssetClass = UMassBattleProjectileConfigDataAsset::StaticClass();
		NewAsset = CastChecked<UMassBattleProjectileConfigDataAsset>(Tools.CreateAsset(AssetName, PackagePath, UMassBattleProjectileConfigDataAsset::StaticClass(), Factory));
	}
	const TSharedPtr<FJsonObject>* DataPtr = nullptr;
	if (Spec->TryGetObjectField(TEXT("Data"), DataPtr) || Spec->TryGetObjectField(TEXT("projectile_data"), DataPtr))
	{
		NewAsset->Modify();
		MassBattleProjectileMCP::ApplyObj(NewAsset, *DataPtr);
	}
	if (bSaveAssets) MassBattleProjectileMCP::SaveAsset(NewAsset);
	auto Root = MassBattleProjectileMCP::MakeOk();
	Root->SetStringField(TEXT("asset_path"), NewAsset->GetPathName());
	Root->SetBoolField(TEXT("saved"), bSaveAssets);
	return MassBattleProjectileMCP::ToJson(Root);
}

FString UMassBattleProjectileMCPApi::MCP_ProjectileValidate(const FString& ProjectilePath, const FString& OptionsJson)
{
	auto* Asset = MassBattleProjectileMCP::LoadProj(ProjectilePath);
	auto Root = MassBattleProjectileMCP::MakeOk();
	Root->SetStringField(TEXT("asset_path"), Asset->GetPathName());
	return MassBattleProjectileMCP::ToJson(Root);
}

FString UMassBattleProjectileMCPApi::MCP_ProjectileDelete(const FString& ProjectilePath, const FString& OptionsJson)
{
	ObjectTools::ForceDeleteObjects({ MassBattleProjectileMCP::LoadProj(ProjectilePath) }, false);
	return MassBattleProjectileMCP::ToJson(MassBattleProjectileMCP::MakeOk());
}
