// Copyright (c) 2025-2026 Winyunq. All rights reserved.
#include "MassBattleUnitMCPApi.h"
#include "PropertyPathHelpers.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"
#include "Serialization/MemoryWriter.h"
#include "MBSTSingleTurretEditorLibrary.h"
#include "MBSTSingleTurretAsset.h"
#include "MBSTSceneAnimInstance.h"
#include "MBSTSingleTurretTypes.h"
#include "InterchangeManager.h"
#include "InterchangeProjectSettings.h"
#include "InterchangeGenericAssetsPipeline.h"
#include "InterchangeTranslatorBase.h"
#include "InterchangeSceneNode.h"
#include "Nodes/InterchangeBaseNodeContainer.h"
#include "Components/ArrowComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Misc/SecureHash.h"
#include "Animation/AnimSequence.h"
#include "MaterialEditingLibrary.h"
#include "MassBattleUnitSource.h"
#include "Rendering/MassBattleSceneModel.h"
#include "Components/ChildActorComponent.h"
#include "AssetRegistry/AssetRegistryHelpers.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Kismet2/BlueprintEditorUtils.h"

#include "Animation/AnimSequence.h"
#include "MassBattleATTDataAsset.h"
#include "MassBattleATTBakeLibrary.h"
#include "MassBattleFuncLibEd.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SCS_Node.h"
#include "Engine/SimpleConstructionScript.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "DataAssets/MassBattleAgentConfigDataAsset.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/Blueprint.h"
#include "Engine/Engine.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshSocket.h"
#include "HAL/FileManager.h"
#include "Framework/Application/SlateApplication.h"
#include "IAssetTools.h"
#include "MassBattleEnums.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "MeshDescription.h"
#include "NiagaraSystem.h"
#include "NiagaraEmitter.h"
#include "NiagaraMeshRendererProperties.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceConstant.h"
#include "PreviewScene.h"
#include "PhysicsEngine/BodySetup.h"
#include "MassBattleMCPBridge.h"
#include "Editor.h"
#include "ObjectTools.h"
#include "Rendering/MassBattleAgentRenderer.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "JsonObjectConverter.h"
#include "Serialization/JsonWriter.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshCompiler.h"
#include "StaticMeshOperations.h"
#include "StaticMeshResources.h"
#include "StructUtils/InstancedStruct.h"
#include "UObject/StructOnScope.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UnrealType.h"

DEFINE_LOG_CATEGORY(LogMassBattleUnitMCPApi);

namespace MassBattleUnitMCP
{
static constexpr int32 MaxDefaultUnitList = 200;
static constexpr int32 MaxPropertyDepth = 5;

enum class EFieldRole : uint8
{
	AuthoringConfig,
	SharedTypeConfig,
	SpawnInitialState,
	RuntimeState,
	SystemOwned,
	Deprecated,
	VisibilityControl,
	ExtensionConfig
};

struct FResolvedPropertyPath
{
	FProperty* Property = nullptr;
	void* ValuePtr = nullptr;
	FString Error;
};

struct FPatchPreview
{
	FString Path;
	FString Operation;
	FString Before;
	FString After;
	FString Error;
};

static FString RoleToString(const EFieldRole Role)
{
	switch (Role)
	{
	case EFieldRole::AuthoringConfig: return TEXT("AuthoringConfig");
	case EFieldRole::SharedTypeConfig: return TEXT("SharedTypeConfig");
	case EFieldRole::SpawnInitialState: return TEXT("SpawnInitialState");
	case EFieldRole::RuntimeState: return TEXT("RuntimeState");
	case EFieldRole::SystemOwned: return TEXT("SystemOwned");
	case EFieldRole::Deprecated: return TEXT("Deprecated");
	case EFieldRole::VisibilityControl: return TEXT("VisibilityControl");
	case EFieldRole::ExtensionConfig: return TEXT("ExtensionConfig");
	default: return TEXT("Unknown");
	}
}

static EFieldRole ClassifyTopLevelField(const FString& Name)
{
	static const TSet<FString> RuntimeFields = {
		TEXT("Agent"), TEXT("Locating"), TEXT("Rotating"), TEXT("EventRT"), TEXT("Visualizing"),
		TEXT("Animating"), TEXT("Tracing"), TEXT("TracingShared"), TEXT("Moving"), TEXT("Navigating"),
		TEXT("Gathering"), TEXT("Appearing"), TEXT("Patrolling"), TEXT("Reinforcing"),
		TEXT("Returning"), TEXT("Attacking"), TEXT("Debuffing"), TEXT("BeingSelect"),
		TEXT("BeingHit"), TEXT("Dying")
	};
	static const TSet<FString> SharedFields = {
		TEXT("PhysicsShared"), TEXT("CurveShared"), TEXT("TrafficShared"), TEXT("LODShared"), TEXT("AnimShared")
	};
	static const TSet<FString> DeprecatedFields = {
		TEXT("Scale"), TEXT("Curves"), TEXT("Animation"), TEXT("Render"), TEXT("RenderShared")
	};

	if (Name.StartsWith(TEXT("bShow")) || Name == TEXT("bHideRuntimeFragments"))
	{
		return EFieldRole::VisibilityControl;
	}
	if (Name.StartsWith(TEXT("bMigrated")) || Name == TEXT("DataVersion"))
	{
		return EFieldRole::SystemOwned;
	}
	if (RuntimeFields.Contains(Name))
	{
		return EFieldRole::RuntimeState;
	}
	if (SharedFields.Contains(Name))
	{
		return EFieldRole::SharedTypeConfig;
	}
	if (DeprecatedFields.Contains(Name))
	{
		return EFieldRole::Deprecated;
	}
	if (Name == TEXT("ExtraData"))
	{
		return EFieldRole::ExtensionConfig;
	}
	if (Name == TEXT("SubType") || Name == TEXT("StyleType") || Name == TEXT("Scaling"))
	{
		return EFieldRole::SpawnInitialState;
	}
	return EFieldRole::AuthoringConfig;
}

static bool ShouldSkipTopLevelField(const FString& Name, const TSharedPtr<FJsonObject>& Options)
{
	bool bOmitRuntime = true;
	bool bOmitSystem = true;
	bool bOmitDeprecated = true;
	bool bOmitVisibility = true;

	if (Options.IsValid())
	{
		Options->TryGetBoolField(TEXT("omit_runtime"), bOmitRuntime);
		Options->TryGetBoolField(TEXT("omit_system"), bOmitSystem);
		Options->TryGetBoolField(TEXT("omit_deprecated"), bOmitDeprecated);
		Options->TryGetBoolField(TEXT("omit_visibility"), bOmitVisibility);
	}

	const EFieldRole Role = ClassifyTopLevelField(Name);
	return (Role == EFieldRole::RuntimeState && bOmitRuntime)
		|| (Role == EFieldRole::SystemOwned && bOmitSystem)
		|| (Role == EFieldRole::Deprecated && bOmitDeprecated)
		|| (Role == EFieldRole::VisibilityControl && bOmitVisibility);
}

static bool ShouldSkipNestedField(const FString& Name)
{
	return Name == TEXT("DeterministicHash")
		|| Name.StartsWith(TEXT("bMigrated"))
		|| Name.StartsWith(TEXT("Deprecated"))
		|| Name.EndsWith(TEXT("_DEPRECATED"));
}

static FString ToJsonString(const TSharedPtr<FJsonObject>& Root)
{
	FString Output;
	TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Output);
	if (Root.IsValid())
	{
		FJsonSerializer::Serialize(Root.ToSharedRef(), Writer);
	}
	return Output;
}

static FString ToJsonString(const TArray<TSharedPtr<FJsonValue>>& Array)
{
	FString Output;
	TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Output);
	FJsonSerializer::Serialize(Array, Writer);
	return Output;
}

static TSharedPtr<FJsonObject> MakeSuccess()
{
	TSharedPtr<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetBoolField(TEXT("success"), true);
	return Root;
}

static FString MakeErrorJson(const FString& Error)
{
	TSharedPtr<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetBoolField(TEXT("success"), false);
	Root->SetStringField(TEXT("error"), Error);
	return ToJsonString(Root);
}

static TSharedPtr<FJsonObject> ParseObject(const FString& Json)
{
	if (Json.TrimStartAndEnd().IsEmpty())
	{
		return MakeShared<FJsonObject>();
	}

	TSharedPtr<FJsonObject> Object;
	TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
	if (!FJsonSerializer::Deserialize(Reader, Object) || !Object.IsValid())
	{
		return nullptr;
	}
	return Object;
}

static TArray<TSharedPtr<FJsonValue>> ParseArrayField(const TSharedPtr<FJsonObject>& Object, const FString& FieldName)
{
	const TArray<TSharedPtr<FJsonValue>>* Array = nullptr;
	if (Object.IsValid() && Object->TryGetArrayField(FieldName, Array))
	{
		return *Array;
	}
	return {};
}

static bool TryGetIntField(const TSharedPtr<FJsonObject>& Object, const FString& FieldName, int32& OutValue)
{
	double Number = 0.0;
	if (Object.IsValid() && Object->TryGetNumberField(FieldName, Number))
	{
		OutValue = static_cast<int32>(Number);
		return true;
	}
	return false;
}

static FString GetSavedRoot()
{
	return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("MassBattleEditorMCP"));
}

static FString GetAuditDir()
{
	return FPaths::Combine(GetSavedRoot(), TEXT("Audit"));
}

static FString GetExportDir()
{
	return FPaths::Combine(GetSavedRoot(), TEXT("Exports"));
}

static FString GetPluginRootDir()
{
	return FPaths::Combine(FPaths::ProjectPluginsDir(), TEXT("MassBattleEditorMCP"));
}

static FString GetUnitManagementStyleDir()
{
	return FPaths::Combine(GetPluginRootDir(), TEXT("Resources"), TEXT("UnitManagementStyles"));
}

static TArray<FString> ReadStringArrayField(const TSharedPtr<FJsonObject>& Object, const FString& FieldName)
{
	TArray<FString> Result;
	const TArray<TSharedPtr<FJsonValue>>* Array = nullptr;
	if (Object.IsValid() && Object->TryGetArrayField(FieldName, Array))
	{
		for (const TSharedPtr<FJsonValue>& Value : *Array)
		{
			const FString Text = Value->AsString();
			if (!Text.IsEmpty())
			{
				Result.Add(Text);
			}
		}
	}
	return Result;
}

static TSharedPtr<FJsonObject> LoadJsonFileObject(const FString& FilePath)
{
	FString JsonText;
	if (!FFileHelper::LoadFileToString(JsonText, *FilePath))
	{
		return nullptr;
	}
	return ParseObject(JsonText);
}

static FString FindConfigFileById(const FString& Directory, const FString& ConfigId)
{
	TArray<FString> Files;
	IFileManager::Get().FindFilesRecursive(Files, *Directory, TEXT("*.json"), true, false);
	Files.Sort();

	const FString WantedId = ConfigId.IsEmpty() ? TEXT("default") : ConfigId;
	for (const FString& File : Files)
	{
		const FString BaseName = FPaths::GetBaseFilename(File);
		if (BaseName.Equals(WantedId, ESearchCase::IgnoreCase) || BaseName.StartsWith(WantedId + TEXT("."), ESearchCase::IgnoreCase))
		{
			return File;
		}

		TSharedPtr<FJsonObject> Config = LoadJsonFileObject(File);
		FString Id;
		if (Config.IsValid() && Config->TryGetStringField(TEXT("id"), Id) && Id.Equals(WantedId, ESearchCase::IgnoreCase))
		{
			return File;
		}
	}
	return FString();
}

static TSharedPtr<FJsonObject> LoadUnitStyleConfig(const TSharedPtr<FJsonObject>& Options)
{
	FString StyleId = TEXT("default");
	if (Options.IsValid())
	{
		Options->TryGetStringField(TEXT("style_profile"), StyleId);
		Options->TryGetStringField(TEXT("style_config"), StyleId);
		Options->TryGetStringField(TEXT("unit_style"), StyleId);
	}

	const FString FilePath = FindConfigFileById(GetUnitManagementStyleDir(), StyleId);
	return FilePath.IsEmpty() ? nullptr : LoadJsonFileObject(FilePath);
}

static FString GetObjectPathString(const UObject* Object)
{
	return Object ? Object->GetPathName() : FString();
}

static FString NormalizeObjectPath(const FString& InPath)
{
	FString Path = InPath.TrimStartAndEnd();
	if (Path.IsEmpty() || Path.Contains(TEXT(".")))
	{
		return Path;
	}

	FString PackagePath;
	FString AssetName;
	if (Path.Split(TEXT("/"), &PackagePath, &AssetName, ESearchCase::CaseSensitive, ESearchDir::FromEnd))
	{
		return Path + TEXT(".") + AssetName;
	}
	return Path;
}

static UMassBattleAgentConfigDataAsset* LoadUnit(const FString& UnitPath, FString& OutError)
{
	UObject* Object = FSoftObjectPath(NormalizeObjectPath(UnitPath)).TryLoad();
	UMassBattleAgentConfigDataAsset* Unit = Cast<UMassBattleAgentConfigDataAsset>(Object);
	if (AMassBattleUnitSource* Source = AMassBattleUnitSource::Resolve(Object))
	{
		if (!Source->GetSourceAsset())
		{
			OutError = TEXT("The source Actor must belong to a Blueprint asset.");
			return nullptr;
		}
		Unit = Source->UnitData;
	}
	if (!Unit)
	{
		OutError = FString::Printf(TEXT("Failed to load UMassBattleAgentConfigDataAsset: %s"), *UnitPath);
	}
	return Unit;
}

static TArray<FName> DefaultScanRoots(const TSharedPtr<FJsonObject>& Options)
{
	TArray<FName> Roots;
	const TSharedPtr<FJsonObject> StyleConfig = LoadUnitStyleConfig(Options);
	for (const FString& Root : ReadStringArrayField(StyleConfig, TEXT("default_scan_roots")))
	{
		Roots.Add(FName(*Root));
	}
	if (Roots.IsEmpty())
	{
		Roots = { FName(TEXT("/MassBattle/Demo")), FName(TEXT("/MassBattle/Test")) };
	}
	return Roots;
}

static TArray<FName> ParseRoots(const TSharedPtr<FJsonObject>& Options)
{
	TArray<FName> Roots;
	const TArray<TSharedPtr<FJsonValue>>* RootArray = nullptr;
	if (Options.IsValid() && Options->TryGetArrayField(TEXT("roots"), RootArray))
	{
		for (const TSharedPtr<FJsonValue>& Value : *RootArray)
		{
			FString Root = Value->AsString();
			if (!Root.IsEmpty())
			{
				Roots.Add(FName(*Root));
			}
		}
	}

	if (Roots.IsEmpty())
	{
		Roots = DefaultScanRoots(Options);
		bool bIncludeProject = false;
		if (Options.IsValid() && Options->TryGetBoolField(TEXT("include_project"), bIncludeProject) && bIncludeProject)
		{
			const TSharedPtr<FJsonObject> StyleConfig = LoadUnitStyleConfig(Options);
			TArray<FString> ProjectRoots = ReadStringArrayField(StyleConfig, TEXT("project_scan_roots"));
			if (ProjectRoots.IsEmpty())
			{
				ProjectRoots.Add(TEXT("/Game"));
			}
			for (const FString& ProjectRoot : ProjectRoots)
			{
				Roots.Add(FName(*ProjectRoot));
			}
		}
	}
	return Roots;
}

static IAssetRegistry& GetAssetRegistry()
{
	return FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
}

static TArray<FAssetData> ScanUnitAssets(const TSharedPtr<FJsonObject>& Options)
{
	TArray<FName> Roots = ParseRoots(Options);
	TArray<FString> RootStrings;
	for (const FName& Root : Roots)
	{
		RootStrings.Add(Root.ToString());
	}

	IAssetRegistry& Registry = GetAssetRegistry();
	if (!RootStrings.IsEmpty())
	{
		Registry.ScanPathsSynchronous(RootStrings, true);
	}

	FARFilter Filter;
	Filter.ClassPaths.Add(UMassBattleAgentConfigDataAsset::StaticClass()->GetClassPathName());
	Filter.bRecursiveClasses = true;
	Filter.bRecursivePaths = true;
	Filter.PackagePaths = Roots;

	TArray<FAssetData> Assets;
	Registry.GetAssets(Filter, Assets);
	Filter.ClassPaths = { AMassBattleUnitSource::StaticClass()->GetClassPathName() };
	TArray<FAssetData> Sources;
	UAssetRegistryHelpers::GetBlueprintAssets(Filter, Sources);
	Assets.Append(Sources);
	Assets.Sort([](const FAssetData& A, const FAssetData& B)
	{
		return A.GetObjectPathString() < B.GetObjectPathString();
	});
	return Assets;
}

static bool ResolvePropertyPath(UObject* Object, const FString& Path, FResolvedPropertyPath& Out)
{
	// MCP uses dotted array indices. UE uses Field[index].
	TArray<FString> Parts;
	Path.ParseIntoArray(Parts, TEXT("."), false);
	for (int32 I = Parts.Num() - 1; I > 0; --I)
	{
		if (!Parts[I].IsNumeric()) continue;
		Parts[I - 1] += TEXT("[") + Parts[I] + TEXT("]");
		Parts.RemoveAt(I);
	}
	Out.Error = FString::Printf(TEXT("Invalid unit property: %s"), *Path);
	if (!Object || Path.IsEmpty() || Path.Contains(TEXT("[")) || Path.Contains(TEXT("-"))) return false;
	FCachedPropertyPath Native(FString::Join(Parts, TEXT(".")));
	if (!Native.Resolve(Object) || !Native.GetCachedAddress()) return false;
	for (int32 I = 0; I < Native.GetNumSegments(); ++I)
	{
		const auto& Segment = Native.GetSegment(I);
		FProperty* Field = CastField<FProperty>(Segment.GetField().ToField());
		if (!Field) return false;
		if (Segment.GetArrayIndex() != INDEX_NONE)
		{
			auto* Array = CastField<FArrayProperty>(Field);
			if (!Array) return false;
			Field = Array->Inner;
		}
		if (I + 1 < Native.GetNumSegments() && !Field->IsA<FStructProperty>()) return false;
		Out.Property = Field;
	}
	Out.ValuePtr = Native.GetCachedAddress();
	Out.Error.Reset();
	return true;
}

// Compare what UE saves, independent of shared-fragment pointer equality.
static bool SameExportValue(const FResolvedPropertyPath& A, const FResolvedPropertyPath& B)
{
	if (A.Property != B.Property) return false;
	auto Write = [](const FResolvedPropertyPath& Field, TArray<uint8>& Bytes)
	{
		FMemoryWriter Writer(Bytes, true);
		FObjectAndNameAsStringProxyArchive Archive(Writer, false);
		FStructuredArchiveFromArchive Structured(Archive);
		Field.Property->SerializeItem(Structured.GetSlot(), Field.ValuePtr, nullptr);
		return !Archive.IsError();
	};
	TArray<uint8> Left, Right;
	return Write(A, Left) && Write(B, Right) && Left == Right;
}

static bool CopyUnitField(UObject* Source, UObject* Destination, const FString& Path)
{
	FResolvedPropertyPath From, To;
	if (!ResolvePropertyPath(Source, Path, From) || !ResolvePropertyPath(Destination, Path, To)
		|| From.Property != To.Property) return false;
	To.Property->CopyCompleteValue(To.ValuePtr, From.ValuePtr);
	return true;
}

static FString ExportProperty(FProperty* Property, const void* ValuePtr)
{
	if (!Property || !ValuePtr)
	{
		return FString();
	}

	FString Text;
	Property->ExportTextItem_Direct(Text, ValuePtr, nullptr, nullptr, PPF_None);
	return Text;
}

static bool TryExportPath(UObject* Object, const FString& Path, FString& OutText)
{
	FResolvedPropertyPath Resolved;
	if (!ResolvePropertyPath(Object, Path, Resolved))
	{
		return false;
	}
	OutText = ExportProperty(Resolved.Property, Resolved.ValuePtr);
	return true;
}

static FString JsonValueToImportText(const TSharedPtr<FJsonValue>& Value)
{
	if (!Value.IsValid())
	{
		return TEXT("");
	}

	switch (Value->Type)
	{
	case EJson::String:
		return Value->AsString();
	case EJson::Number:
		return FString::SanitizeFloat(Value->AsNumber());
	case EJson::Boolean:
		return Value->AsBool() ? TEXT("True") : TEXT("False");
	case EJson::Object:
	{
		FString Output;
		TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Output);
		FJsonSerializer::Serialize(Value->AsObject().ToSharedRef(), Writer);
		return Output;
	}
	case EJson::Array:
		return ToJsonString(Value->AsArray());
	case EJson::Null:
	default:
		return TEXT("");
	}
}

static bool ComputePatchAfterValue(FProperty* Property, const FString& BeforeText, const TSharedPtr<FJsonObject>& Patch, FString& OutAfter, FString& OutError)
{
	FString Operation = TEXT("set");
	Patch->TryGetStringField(TEXT("op"), Operation);
	Patch->TryGetStringField(TEXT("operation"), Operation);

	if (Operation.Equals(TEXT("set"), ESearchCase::IgnoreCase))
	{
		const TSharedPtr<FJsonValue> Value = Patch->TryGetField(TEXT("value"));
		if (!Value.IsValid())
		{
			OutError = TEXT("set patch requires 'value'");
			return false;
		}
		OutAfter = JsonValueToImportText(Value);
		return true;
	}

	if (Operation.Equals(TEXT("append"), ESearchCase::IgnoreCase))
	{
		const TSharedPtr<FJsonValue> Value = Patch->TryGetField(TEXT("value"));
		if (!Value.IsValid())
		{
			OutError = TEXT("append patch requires 'value'");
			return false;
		}
		OutAfter = BeforeText + TEXT(" + ") + JsonValueToImportText(Value);
		return true;
	}

	const TSharedPtr<FJsonValue> Value = Patch->TryGetField(TEXT("value"));
	if (!Value.IsValid() || Value->Type != EJson::Number)
	{
		OutError = FString::Printf(TEXT("%s patch requires numeric 'value'"), *Operation);
		return false;
	}

	if (!Property->IsA<FNumericProperty>())
	{
		OutError = FString::Printf(TEXT("%s patch requires numeric target property"), *Operation);
		return false;
	}

	const double Before = FCString::Atod(*BeforeText);
	const double Arg = Value->AsNumber();
	double After = Before;
	if (Operation.Equals(TEXT("multiply"), ESearchCase::IgnoreCase))
	{
		After = Before * Arg;
	}
	else if (Operation.Equals(TEXT("add"), ESearchCase::IgnoreCase) || Operation.Equals(TEXT("increase"), ESearchCase::IgnoreCase))
	{
		After = Before + Arg;
	}
	else if (Operation.Equals(TEXT("subtract"), ESearchCase::IgnoreCase) || Operation.Equals(TEXT("decrease"), ESearchCase::IgnoreCase))
	{
		After = Before - Arg;
	}
	else
	{
		OutError = FString::Printf(TEXT("Unsupported patch operation: %s"), *Operation);
		return false;
	}

	OutAfter = FString::SanitizeFloat(After);
	return true;
}

static bool ApplyImportText(FProperty* Property, void* ValuePtr, const FString& ImportText, UObject* Owner, FString& OutError)
{
	if (!Property || !ValuePtr)
	{
		OutError = TEXT("Invalid property target");
		return false;
	}

	const TCHAR* Result = Property->ImportText_Direct(*ImportText, ValuePtr, Owner, PPF_None);
	if (!Result)
	{
		OutError = FString::Printf(TEXT("Failed to import '%s' into %s"), *ImportText, *Property->GetName());
		return false;
	}
	return true;
}

static bool ApplyJsonValueToProperty(FProperty* Property, void* ValuePtr, const TSharedPtr<FJsonValue>& Value, UObject* Owner, FString& OutError)
{
	if (!Property || !ValuePtr || !Value.IsValid())
	{
		OutError = TEXT("Invalid JSON property assignment target");
		return false;
	}

	// MCP exposes fragments as {Struct, Value}. UE 5.8 uses _structType.
	const auto Import = FJsonObjectConverter::CustomImportCallback::CreateLambda(
		[&OutError](const TSharedPtr<FJsonValue>& Json, FProperty* Field, void* Dest)
		{
			const FStructProperty* Struct = CastField<FStructProperty>(Field);
			if (!Struct || Struct->Struct != FInstancedStruct::StaticStruct() || Json->Type != EJson::Object)
				return false;
			const auto Object = Json->AsObject();
			if (Object->HasField(TEXT("_structType"))) return false;
			FString Type;
			const TSharedPtr<FJsonObject>* Fields = nullptr;
			if (!Object->TryGetStringField(TEXT("Struct"), Type) || !Object->TryGetObjectField(TEXT("Value"), Fields))
			{
				OutError = TEXT("Expected a typed fragment with object fields.");
				return true;
			}
			auto Native = MakeShared<FJsonObject>();
			Native->Values = (*Fields)->Values;
			Native->SetStringField(TEXT("_structType"), Type);
			if (!FJsonObjectConverter::JsonValueToUProperty(MakeShared<FJsonValueObject>(Native), Field, Dest))
				OutError = FString::Printf(TEXT("Invalid fragment %s"), *Type);
			return true;
		});
	FText Reason;
	if (!FJsonObjectConverter::JsonValueToUProperty(Value, Property, ValuePtr, 0, 0, false, &Reason, &Import))
	{
		OutError = Reason.IsEmpty() ? Property->GetName() : Reason.ToString();
		return false;
	}
	return OutError.IsEmpty();
}

static FPatchPreview PreviewPatch(UObject* Object, const TSharedPtr<FJsonObject>& Patch)
{
	FPatchPreview Preview;
	if (!Object || !Patch.IsValid())
	{
		Preview.Error = TEXT("Invalid object or patch");
		return Preview;
	}

	if (!Patch->TryGetStringField(TEXT("path"), Preview.Path) && !Patch->TryGetStringField(TEXT("field"), Preview.Path))
	{
		Preview.Error = TEXT("Patch requires 'path'");
		return Preview;
	}
	Patch->TryGetStringField(TEXT("op"), Preview.Operation);
	Patch->TryGetStringField(TEXT("operation"), Preview.Operation);
	if (Preview.Operation.IsEmpty())
	{
		Preview.Operation = TEXT("set");
	}

	FResolvedPropertyPath Resolved;
	if (!ResolvePropertyPath(Object, Preview.Path, Resolved))
	{
		Preview.Error = Resolved.Error;
		return Preview;
	}

	Preview.Before = ExportProperty(Resolved.Property, Resolved.ValuePtr);
	if (Preview.Operation.Equals(TEXT("append"), ESearchCase::IgnoreCase) && !Resolved.Property->IsA<FArrayProperty>())
	{
		Preview.Error = FString::Printf(TEXT("append patch requires array target property, got %s"), *Resolved.Property->GetName());
		return Preview;
	}

	FString Error;
	if (!ComputePatchAfterValue(Resolved.Property, Preview.Before, Patch, Preview.After, Error))
	{
		Preview.Error = Error;
	}
	return Preview;
}

static bool ApplyPatch(UObject* Object, const TSharedPtr<FJsonObject>& Patch, bool bForce, FPatchPreview& OutPreview)
{
	OutPreview = PreviewPatch(Object, Patch);
	if (!OutPreview.Error.IsEmpty())
	{
		return false;
	}

	FString Expected;
	if (!bForce && Patch->TryGetStringField(TEXT("expected_before"), Expected) && Expected != OutPreview.Before)
	{
		OutPreview.Error = FString::Printf(TEXT("Conflict at %s. Expected '%s', current '%s'"), *OutPreview.Path, *Expected, *OutPreview.Before);
		return false;
	}

	FResolvedPropertyPath Resolved;
	if (!ResolvePropertyPath(Object, OutPreview.Path, Resolved))
	{
		OutPreview.Error = Resolved.Error;
		return false;
	}

	FString Error;
	if (OutPreview.Operation.Equals(TEXT("append"), ESearchCase::IgnoreCase))
	{
		FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Resolved.Property);
		if (!ArrayProperty)
		{
			OutPreview.Error = FString::Printf(TEXT("append patch requires array target property, got %s"), *Resolved.Property->GetName());
			return false;
		}

		const TSharedPtr<FJsonValue> Value = Patch->TryGetField(TEXT("value"));
		if (!Value.IsValid())
		{
			OutPreview.Error = TEXT("append patch requires 'value'");
			return false;
		}

		FScriptArrayHelper Helper(ArrayProperty, Resolved.ValuePtr);
		const int32 NewIndex = Helper.AddValue();
		if (!ApplyJsonValueToProperty(ArrayProperty->Inner, Helper.GetRawPtr(NewIndex), Value, Object, Error))
		{
			Helper.RemoveValues(NewIndex, 1);
			OutPreview.Error = Error;
			return false;
		}

		OutPreview.After = ExportProperty(ArrayProperty, Resolved.ValuePtr);
		return true;
	}

	// JSON arrays are not valid Unreal ImportText syntax ("[]" vs "()"), and
	// array-of-struct values should not be round-tripped through text anyway.
	// Apply the reflected JSON value directly so an explicit empty array really
	// clears inherited template entries such as Attack.SpawnProjectile.
	if (Resolved.Property->IsA<FArrayProperty>())
	{
		const TSharedPtr<FJsonValue> Value = Patch->TryGetField(TEXT("value"));
		if (!Value.IsValid() || Value->Type != EJson::Array)
		{
			OutPreview.Error = TEXT("set patch for an array property requires a JSON array value");
			return false;
		}
		// A full replacement must not reuse initialized FInstancedStruct types by index.
		FScriptArrayHelper(CastFieldChecked<FArrayProperty>(Resolved.Property), Resolved.ValuePtr).EmptyValues();
		if (!ApplyJsonValueToProperty(Resolved.Property, Resolved.ValuePtr, Value, Object, Error))
		{
			OutPreview.Error = Error;
			return false;
		}
		OutPreview.After = ExportProperty(Resolved.Property, Resolved.ValuePtr);
		return true;
	}

	if (!ApplyImportText(Resolved.Property, Resolved.ValuePtr, OutPreview.After, Object, Error))
	{
		OutPreview.Error = Error;
		return false;
	}
	return true;
}

static TSharedPtr<FJsonObject> PatchPreviewToJson(const FPatchPreview& Preview)
{
	TSharedPtr<FJsonObject> Object = MakeShared<FJsonObject>();
	Object->SetStringField(TEXT("path"), Preview.Path);
	Object->SetStringField(TEXT("operation"), Preview.Operation);
	Object->SetStringField(TEXT("before"), Preview.Before);
	Object->SetStringField(TEXT("after"), Preview.After);
	if (!Preview.Error.IsEmpty())
	{
		Object->SetStringField(TEXT("error"), Preview.Error);
	}
	return Object;
}

static TSharedPtr<FJsonValue> PropertyToJsonValue(FProperty* Property, const void* ValuePtr, int32 Depth)
{
	if (!Property || !ValuePtr)
	{
		return MakeShared<FJsonValueNull>();
	}

	if (Property->IsA<FBoolProperty>() || Property->IsA<FNumericProperty>() || Property->IsA<FEnumProperty>()
		|| Property->IsA<FStrProperty>() || Property->IsA<FTextProperty>() || Property->IsA<FNameProperty>())
		return FJsonObjectConverter::UPropertyToJsonValue(Property, ValuePtr);
	if (FSoftObjectProperty* SoftObject = CastField<FSoftObjectProperty>(Property))
	{
		return MakeShared<FJsonValueString>(SoftObject->GetPropertyValue(ValuePtr).ToString());
	}
	if (FSoftClassProperty* SoftClass = CastField<FSoftClassProperty>(Property))
	{
		return MakeShared<FJsonValueString>(SoftClass->GetPropertyValue(ValuePtr).ToString());
	}
	if (FObjectPropertyBase* ObjectProperty = CastField<FObjectPropertyBase>(Property))
	{
		return MakeShared<FJsonValueString>(GetObjectPathString(ObjectProperty->GetObjectPropertyValue(ValuePtr)));
	}
	if (FStructProperty* StructProperty = CastField<FStructProperty>(Property))
	{
		if (Depth <= 0)
		{
			return MakeShared<FJsonValueString>(ExportProperty(Property, ValuePtr));
		}

		TSharedPtr<FJsonObject> Object = MakeShared<FJsonObject>();
		for (TFieldIterator<FProperty> It(StructProperty->Struct); It; ++It)
		{
			FProperty* Child = *It;
			if (ShouldSkipNestedField(Child->GetName()))
			{
				continue;
			}
			Object->SetField(Child->GetName(), PropertyToJsonValue(Child, Child->ContainerPtrToValuePtr<void>(ValuePtr), Depth - 1));
		}
		return MakeShared<FJsonValueObject>(Object);
	}
	if (FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property))
	{
		FScriptArrayHelper Helper(ArrayProperty, ValuePtr);
		TArray<TSharedPtr<FJsonValue>> Array;
		const int32 Limit = FMath::Min(Helper.Num(), 64);
		for (int32 Index = 0; Index < Limit; ++Index)
		{
			Array.Add(PropertyToJsonValue(ArrayProperty->Inner, Helper.GetRawPtr(Index), Depth - 1));
		}
		if (Helper.Num() > Limit)
		{
			Array.Add(MakeShared<FJsonValueString>(FString::Printf(TEXT("<truncated %d more>"), Helper.Num() - Limit)));
		}
		return MakeShared<FJsonValueArray>(Array);
	}

	return MakeShared<FJsonValueString>(ExportProperty(Property, ValuePtr));
}

static TArray<FString> GetFallbackSimpleTopLevelFields()
{
	return {
		TEXT("SubType"),
		TEXT("StyleType"),
		TEXT("Scaling"),
		TEXT("Collider"),
		TEXT("PhysicsShared"),
		TEXT("Health"),
		TEXT("Move"),
		TEXT("Attack"),
		TEXT("Damage"),
		TEXT("Defence"),
		TEXT("Trace"),
		TEXT("Visualize"),
		TEXT("LODShared"),
		TEXT("AnimShared")
	};
}

static TSet<FString> GetSimpleTopLevelFields(const TSharedPtr<FJsonObject>& Options)
{
	TArray<FString> Fields = ReadStringArrayField(LoadUnitStyleConfig(Options), TEXT("simple_top_level_fields"));
	if (Fields.IsEmpty())
	{
		Fields = GetFallbackSimpleTopLevelFields();
	}

	TSet<FString> Result;
	for (const FString& Field : Fields)
	{
		if (!Field.IsEmpty())
		{
			Result.Add(Field);
		}
	}
	return Result;
}

static bool JsonValueIsEmptyObjectOrArray(const TSharedPtr<FJsonValue>& Value)
{
	if (!Value.IsValid())
	{
		return true;
	}
	if (Value->Type == EJson::Object)
	{
		TSharedPtr<FJsonObject> Object = Value->AsObject();
		return !Object.IsValid() || Object->Values.IsEmpty();
	}
	if (Value->Type == EJson::Array)
	{
		return Value->AsArray().IsEmpty();
	}
	return false;
}

static TSharedPtr<FJsonObject> InstancedStructToJson(const FInstancedStruct& InstancedStruct, int32 Depth)
{
	TSharedPtr<FJsonObject> Object = MakeShared<FJsonObject>();
	const UScriptStruct* ScriptStruct = InstancedStruct.GetScriptStruct();
	Object->SetStringField(TEXT("Struct"), ScriptStruct ? ScriptStruct->GetPathName() : FString());
	if (!InstancedStruct.IsValid() || !ScriptStruct || !InstancedStruct.GetMemory())
	{
		return Object;
	}

	if (Depth <= 0)
	{
		FString ValueText;
		FInstancedStruct DefaultValue;
		InstancedStruct.ExportTextItem(ValueText, DefaultValue, nullptr, PPF_None, nullptr);
		Object->SetStringField(TEXT("Value"), ValueText);
		return Object;
	}

	TSharedPtr<FJsonObject> Value = MakeShared<FJsonObject>();
	for (TFieldIterator<FProperty> It(ScriptStruct); It; ++It)
	{
		FProperty* Child = *It;
		if (ShouldSkipNestedField(Child->GetName()))
		{
			continue;
		}
		Value->SetField(Child->GetName(), PropertyToJsonValue(Child, Child->ContainerPtrToValuePtr<void>(InstancedStruct.GetMemory()), Depth - 1));
	}
	Object->SetObjectField(TEXT("Value"), Value);
	return Object;
}

static TArray<TSharedPtr<FJsonValue>> InstancedStructArrayToJson(const TArray<FInstancedStruct>& Values, int32 Depth)
{
	TArray<TSharedPtr<FJsonValue>> Array;
	for (const FInstancedStruct& Value : Values)
	{
		Array.Add(MakeShared<FJsonValueObject>(InstancedStructToJson(Value, Depth)));
	}
	return Array;
}

static TSharedPtr<FJsonObject> ExtraDataToJson(const FMassBattleTemplate& ExtraData, int32 Depth, bool bOmitDefaults)
{
	TSharedPtr<FJsonObject> Object = MakeShared<FJsonObject>();
	if (!bOmitDefaults || !ExtraData.Tags.IsEmpty())
	{
		Object->SetArrayField(TEXT("Tags"), InstancedStructArrayToJson(ExtraData.Tags, Depth));
	}
	if (!bOmitDefaults || !ExtraData.Fragments.IsEmpty())
	{
		Object->SetArrayField(TEXT("Fragments"), InstancedStructArrayToJson(ExtraData.Fragments, Depth));
	}
	if (!bOmitDefaults || !ExtraData.MutableSharedFragments.IsEmpty())
	{
		Object->SetArrayField(TEXT("MutableSharedFragments"), InstancedStructArrayToJson(ExtraData.MutableSharedFragments, Depth));
	}
	if (!bOmitDefaults || !ExtraData.ConstSharedFragments.IsEmpty())
	{
		Object->SetArrayField(TEXT("ConstSharedFragments"), InstancedStructArrayToJson(ExtraData.ConstSharedFragments, Depth));
	}
	if (!bOmitDefaults || !ExtraData.BattleFlags.IsEmpty())
	{
		TArray<TSharedPtr<FJsonValue>> Flags;
		const UEnum* Enum = StaticEnum<EBattleFlags>();
		for (const EBattleFlags Flag : ExtraData.BattleFlags)
		{
			Flags.Add(MakeShared<FJsonValueString>(Enum ? Enum->GetNameStringByValue(static_cast<int64>(Flag)) : FString::FromInt(static_cast<int32>(Flag))));
		}
		Object->SetArrayField(TEXT("BattleFlags"), Flags);
	}
	return Object;
}

static TSharedPtr<FJsonValue> PropertyToEffectiveJsonValue(FProperty* Property, const void* ValuePtr, const void* DefaultValuePtr, int32 Depth, bool bOmitDefaults)
{
	if (!Property || !ValuePtr)
	{
		return nullptr;
	}

	if (bOmitDefaults && DefaultValuePtr && Property->Identical(ValuePtr, DefaultValuePtr, PPF_None))
	{
		return nullptr;
	}

	if (FStructProperty* StructProperty = CastField<FStructProperty>(Property))
	{
		if (Depth <= 0)
		{
			return PropertyToJsonValue(Property, ValuePtr, Depth);
		}

		TSharedPtr<FJsonObject> Object = MakeShared<FJsonObject>();
		for (TFieldIterator<FProperty> It(StructProperty->Struct); It; ++It)
		{
			FProperty* Child = *It;
			if (ShouldSkipNestedField(Child->GetName()))
			{
				continue;
			}
			const void* ChildValuePtr = Child->ContainerPtrToValuePtr<void>(ValuePtr);
			const void* ChildDefaultPtr = DefaultValuePtr ? Child->ContainerPtrToValuePtr<void>(DefaultValuePtr) : nullptr;
			TSharedPtr<FJsonValue> ChildValue = PropertyToEffectiveJsonValue(Child, ChildValuePtr, ChildDefaultPtr, Depth - 1, bOmitDefaults);
			// A full read with include_defaults=true is also used for authoritative
			// verification. Preserve explicit empty containers in that mode so a
			// cleared array can be distinguished from a field that was not read.
			if (ChildValue.IsValid() && (!bOmitDefaults || !JsonValueIsEmptyObjectOrArray(ChildValue)))
			{
				Object->SetField(Child->GetName(), ChildValue);
			}
		}
		if (Object->Values.IsEmpty())
		{
			return nullptr;
		}
		return MakeShared<FJsonValueObject>(Object);
	}

	if (FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property))
	{
		FScriptArrayHelper Helper(ArrayProperty, ValuePtr);
		if (bOmitDefaults && Helper.Num() == 0)
		{
			return nullptr;
		}
		return PropertyToJsonValue(Property, ValuePtr, Depth);
	}

	return PropertyToJsonValue(Property, ValuePtr, Depth);
}

static TArray<FString> ParseStringArrayOption(const TSharedPtr<FJsonObject>& Options, const FString& FieldName)
{
	TArray<FString> Result;
	const TArray<TSharedPtr<FJsonValue>>* Array = nullptr;
	if (Options.IsValid() && Options->TryGetArrayField(FieldName, Array))
	{
		for (const TSharedPtr<FJsonValue>& Value : *Array)
		{
			const FString Text = Value->AsString();
			if (!Text.IsEmpty())
			{
				Result.Add(Text);
			}
		}
	}
	return Result;
}

static bool IsDetailedMode(const TSharedPtr<FJsonObject>& Options)
{
	FString Detail = TEXT("simple");
	if (Options.IsValid())
	{
		Options->TryGetStringField(TEXT("detail"), Detail);
		Options->TryGetStringField(TEXT("mode"), Detail);
		bool bCompact = true;
		if (Options->TryGetBoolField(TEXT("compact"), bCompact) && !bCompact)
		{
			Detail = TEXT("detailed");
		}
	}
	return Detail.Equals(TEXT("detailed"), ESearchCase::IgnoreCase)
		|| Detail.Equals(TEXT("detail"), ESearchCase::IgnoreCase)
		|| Detail.Equals(TEXT("full"), ESearchCase::IgnoreCase);
}

static TArray<FString> GetRequestedObjects(const TSharedPtr<FJsonObject>& Options)
{
	TArray<FString> Objects = ParseStringArrayOption(Options, TEXT("objects"));
	FString SingleObject;
	if (Options.IsValid() && Options->TryGetStringField(TEXT("object"), SingleObject) && !SingleObject.IsEmpty())
	{
		Objects.Add(SingleObject);
	}
	return Objects;
}

static FString GetDetailLabel(const TSharedPtr<FJsonObject>& Options)
{
	if (!GetRequestedObjects(Options).IsEmpty())
	{
		return TEXT("objects");
	}
	return IsDetailedMode(Options) ? TEXT("detailed") : TEXT("simple");
}

static bool ShouldIncludeObjectInUnitJson(const FString& FieldName, const TSharedPtr<FJsonObject>& Options)
{
	const TArray<FString> RequestedObjects = GetRequestedObjects(Options);
	if (!RequestedObjects.IsEmpty())
	{
		for (const FString& ObjectName : RequestedObjects)
		{
			if (FieldName.Equals(ObjectName, ESearchCase::IgnoreCase))
			{
				return true;
			}
		}
		return false;
	}

	if (IsDetailedMode(Options))
	{
		return true;
	}

	return GetSimpleTopLevelFields(Options).Contains(FieldName);
}

static TSharedPtr<FJsonObject> BuildSourceAlignedUnitJson(UMassBattleAgentConfigDataAsset* Unit, const TSharedPtr<FJsonObject>& Options)
{
	TSharedPtr<FJsonObject> Fields = MakeShared<FJsonObject>();
	if (!Unit)
	{
		return Fields;
	}

	const UMassBattleAgentConfigDataAsset* DefaultUnit = GetDefault<UMassBattleAgentConfigDataAsset>();
	bool bIncludeDefaults = false;
	if (Options.IsValid())
	{
		Options->TryGetBoolField(TEXT("include_defaults"), bIncludeDefaults);
	}
	const bool bOmitDefaults = !bIncludeDefaults;
	const bool bDetailed = IsDetailedMode(Options);
	const bool bSpecificObjects = !GetRequestedObjects(Options).IsEmpty();
	const int32 Depth = bDetailed || bSpecificObjects ? MaxPropertyDepth : 3;

	for (TFieldIterator<FProperty> It(Unit->GetClass()); It; ++It)
	{
		FProperty* Property = *It;
		const FString FieldName = Property->GetName();
		if (ShouldSkipTopLevelField(FieldName, Options) || !ShouldIncludeObjectInUnitJson(FieldName, Options))
		{
			continue;
		}

		if (FieldName == TEXT("ExtraData"))
		{
			TSharedPtr<FJsonObject> ExtraDataJson = ExtraDataToJson(Unit->ExtraData, Depth, bOmitDefaults);
			if (!ExtraDataJson->Values.IsEmpty())
			{
				Fields->SetObjectField(TEXT("ExtraData"), ExtraDataJson);
			}
			continue;
		}

		const void* ValuePtr = Property->ContainerPtrToValuePtr<void>(Unit);
		const void* DefaultValuePtr = DefaultUnit ? Property->ContainerPtrToValuePtr<void>(DefaultUnit) : nullptr;
		TSharedPtr<FJsonValue> Value = PropertyToEffectiveJsonValue(Property, ValuePtr, DefaultValuePtr, Depth, bOmitDefaults);
		if (Value.IsValid() && (!bOmitDefaults || !JsonValueIsEmptyObjectOrArray(Value)))
		{
			Fields->SetField(FieldName, Value);
		}
	}
	return Fields;
}

static TSharedPtr<FJsonObject> BuildIgnorePolicyJson()
{
	TSharedPtr<FJsonObject> Policy = MakeShared<FJsonObject>();
	Policy->SetBoolField(TEXT("omit_runtime"), true);
	Policy->SetBoolField(TEXT("omit_system"), true);
	Policy->SetBoolField(TEXT("omit_deprecated"), true);
	Policy->SetBoolField(TEXT("omit_visibility"), true);
	Policy->SetStringField(TEXT("reason"), TEXT("Default output hides runtime cache, system migration state, deprecated migration fields, and editor visibility toggles to reduce context."));

	TArray<TSharedPtr<FJsonValue>> Runtime;
	const TArray<FString> RuntimeExamples = {
		TEXT("Moving"), TEXT("Attacking"), TEXT("Animating"), TEXT("Locating"),
		TEXT("Rotating"), TEXT("BeingHit"), TEXT("Dying"), TEXT("EventRT")
	};
	for (const FString& Name : RuntimeExamples)
	{
		Runtime.Add(MakeShared<FJsonValueString>(Name));
	}
	Policy->SetArrayField(TEXT("runtime_examples"), Runtime);
	return Policy;
}

static FString InferPathCategory(const FString& ObjectPath)
{
	if (ObjectPath.Contains(TEXT("/Demo/Agent/"))) return TEXT("Demo.Agent");
	if (ObjectPath.Contains(TEXT("/Demo/Building/"))) return TEXT("Demo.Building");
	if (ObjectPath.Contains(TEXT("/Demo/Player/"))) return TEXT("Demo.Player");
	if (ObjectPath.Contains(TEXT("/Test/CompoundUnitAsset/Weapon/"))) return TEXT("Test.CompoundWeapon");
	if (ObjectPath.Contains(TEXT("/Test/CompoundUnitAsset/"))) return TEXT("Test.CompoundUnit");
	if (ObjectPath.Contains(TEXT("/Test/"))) return TEXT("Test");
	if (ObjectPath.Contains(TEXT("/Army/"))) return TEXT("Project.Army");
	if (ObjectPath.Contains(TEXT("/Aircraft/"))) return TEXT("Project.Aircraft");
	if (ObjectPath.Contains(TEXT("/Building/"))) return TEXT("Project.Building");
	return TEXT("Uncategorized");
}

static FString InferStyleFamily(const FString& ObjectPath)
{
	const FString Lower = ObjectPath.ToLower();
	if (Lower.Contains(TEXT("tank"))) return TEXT("armored");
	if (Lower.Contains(TEXT("soldier")) || Lower.Contains(TEXT("human"))) return TEXT("infantry");
	if (Lower.Contains(TEXT("zombie"))) return TEXT("creature");
	if (Lower.Contains(TEXT("helicopter")) || Lower.Contains(TEXT("fighterjet")) || Lower.Contains(TEXT("aircraft"))) return TEXT("air");
	if (Lower.Contains(TEXT("camp")) || Lower.Contains(TEXT("spawner")) || Lower.Contains(TEXT("building"))) return TEXT("building");
	if (Lower.Contains(TEXT("cannon")) || Lower.Contains(TEXT("machinegun")) || Lower.Contains(TEXT("rocketlauncher"))) return TEXT("weapon");
	return TEXT("default");
}

static void AddExportedPath(TSharedPtr<FJsonObject> Object, UObject* Source, const FString& JsonName, const FString& PropertyPath)
{
	FString Text;
	if (TryExportPath(Source, PropertyPath, Text))
	{
		Object->SetStringField(JsonName, Text);
	}
}

static TSharedPtr<FJsonObject> BuildUnitSummary(const FAssetData& AssetData, bool bLoadForFields, const TSharedPtr<FJsonObject>& Options)
{
	TSharedPtr<FJsonObject> Object = MakeShared<FJsonObject>();
	const FString ObjectPath = AssetData.GetObjectPathString();
	Object->SetStringField(TEXT("AssetName"), AssetData.AssetName.ToString());
	Object->SetStringField(TEXT("ObjectPath"), ObjectPath);
	Object->SetStringField(TEXT("PackagePath"), AssetData.PackagePath.ToString());
	Object->SetStringField(TEXT("Class"), AssetData.AssetClassPath.ToString());

	if (bLoadForFields)
	{
		FString Error;
		if (UMassBattleAgentConfigDataAsset* Unit = LoadUnit(ObjectPath, Error))
		{
			Object->SetObjectField(TEXT("Data"), BuildSourceAlignedUnitJson(Unit, Options));
		}
	}
	return Object;
}

static void AddRootsToJson(TSharedPtr<FJsonObject> Root, const TSharedPtr<FJsonObject>& Options)
{
	TArray<TSharedPtr<FJsonValue>> RootValues;
	for (const FName& RootPath : ParseRoots(Options))
	{
		RootValues.Add(MakeShared<FJsonValueString>(RootPath.ToString()));
	}
	Root->SetArrayField(TEXT("roots"), RootValues);
}

static bool SaveAsset(UObject* Asset, FString& OutError)
{
	if (AMassBattleUnitSource* Source = Asset ? Asset->GetTypedOuter<AMassBattleUnitSource>() : nullptr)
	{
		Asset = Source->GetSourceAsset();
	}
	if (!Asset)
	{
		OutError = TEXT("Invalid asset");
		return false;
	}
	UPackage* Package = Asset->GetOutermost();
	if (!Package)
	{
		OutError = TEXT("Asset has no package");
		return false;
	}

	Package->MarkPackageDirty();
	const FString PackageFileName = FPackageName::LongPackageNameToFilename(Package->GetName(), FPackageName::GetAssetPackageExtension());
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	if (!UPackage::SavePackage(Package, Asset, *PackageFileName, SaveArgs))
	{
		OutError = FString::Printf(TEXT("Failed to save package: %s"), *PackageFileName);
		return false;
	}
	return true;
}

static void AppendAuditRecord(const TSharedPtr<FJsonObject>& Record)
{
	IFileManager::Get().MakeDirectory(*GetAuditDir(), true);
	const FString AuditPath = FPaths::Combine(GetAuditDir(), TEXT("unit_changes.jsonl"));
	FString Line = ToJsonString(Record) + LINE_TERMINATOR;
	FFileHelper::SaveStringToFile(Line, *AuditPath, FFileHelper::EEncodingOptions::AutoDetect, &IFileManager::Get(), FILEWRITE_Append);
}

static UObject* DuplicateAsset(const FString& SourcePath, const FString& NewAssetName, const FString& PackagePath, FString& OutError)
{
	FString LoadError;
	UMassBattleAgentConfigDataAsset* Source = LoadUnit(SourcePath, LoadError);
	if (!Source)
	{
		OutError = LoadError;
		return nullptr;
	}
	if (!PackagePath.StartsWith(TEXT("/")))
	{
		OutError = TEXT("PackagePath must be a long package path such as /Game/MassBattle/Units");
		return nullptr;
	}
	if (NewAssetName.IsEmpty())
	{
		OutError = TEXT("NewAssetName is required");
		return nullptr;
	}

	IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools")).Get();
	UObject* NewAsset = AssetTools.DuplicateAsset(NewAssetName, PackagePath, Source);
	if (!NewAsset)
	{
		OutError = FString::Printf(TEXT("Failed to duplicate %s to %s/%s"), *SourcePath, *PackagePath, *NewAssetName);
	}
	return NewAsset;
}

static TSharedPtr<FJsonObject> LoadUnitAuthoringDefaults(FString& OutError)
{
	const FString StylePath = FPaths::Combine(
		FPaths::ProjectPluginsDir(),
		TEXT("MassBattleEditorMCP"),
		TEXT("Resources"),
		TEXT("UnitManagementStyles"),
		TEXT("default.massbattle_unit_style.json"));

	FString JsonText;
	if (!FFileHelper::LoadFileToString(JsonText, *StylePath))
	{
		OutError = FString::Printf(TEXT("Failed to read default unit style profile: %s"), *StylePath);
		return nullptr;
	}

	TSharedPtr<FJsonObject> Style = ParseObject(JsonText);
	if (!Style.IsValid())
	{
		OutError = FString::Printf(TEXT("Default unit style profile is not valid JSON: %s"), *StylePath);
		return nullptr;
	}

	const TSharedPtr<FJsonObject>* AuthoringDefaults = nullptr;
	if (!Style->TryGetObjectField(TEXT("authoring_defaults"), AuthoringDefaults) || !AuthoringDefaults || !AuthoringDefaults->IsValid())
	{
		OutError = TEXT("Default unit style profile does not define authoring_defaults");
		return nullptr;
	}
	return *AuthoringDefaults;
}

static FString ResolveDefaultUnitTemplatePath(FString& OutError)
{
	const TSharedPtr<FJsonObject> AuthoringDefaults = LoadUnitAuthoringDefaults(OutError);
	if (!AuthoringDefaults) return FString();
	FString TemplatePath;
	AuthoringDefaults->TryGetStringField(TEXT("default_unit_template"), TemplatePath);
	if (TemplatePath.IsEmpty())
	{
		OutError = TEXT("Default unit template is not configured. Set authoring_defaults.default_unit_template or pass template_unit.");
	}
	return TemplatePath;
}

static bool ResolveCreateTarget(const TSharedPtr<FJsonObject>& Spec, FString& OutAssetName, FString& OutPackagePath, FString& OutUnitPath, FString& OutError)
{
	Spec->TryGetStringField(TEXT("asset_name"), OutAssetName);
	Spec->TryGetStringField(TEXT("package_path"), OutPackagePath);
	Spec->TryGetStringField(TEXT("unit_path"), OutUnitPath);
	Spec->TryGetStringField(TEXT("target_unit"), OutUnitPath);
	Spec->TryGetStringField(TEXT("new_unit_path"), OutUnitPath);

	if ((!OutAssetName.IsEmpty() && !OutPackagePath.IsEmpty()) || OutUnitPath.IsEmpty())
	{
		if (OutAssetName.IsEmpty() || OutPackagePath.IsEmpty())
		{
			OutError = TEXT("Create spec requires either unit_path/new_unit_path or both asset_name and package_path");
			return false;
		}
		OutUnitPath = OutPackagePath / OutAssetName + TEXT(".") + OutAssetName;
		return true;
	}

	FString ObjectPath = OutUnitPath;
	FString PackageName;
	FString ObjectName;
	if (!ObjectPath.Split(TEXT("."), &PackageName, &ObjectName, ESearchCase::CaseSensitive, ESearchDir::FromEnd))
	{
		ObjectName = FPackageName::GetLongPackageAssetName(ObjectPath);
		PackageName = ObjectPath;
	}

	if (ObjectName.IsEmpty())
	{
		OutError = FString::Printf(TEXT("Could not resolve asset name from unit_path: %s"), *OutUnitPath);
		return false;
	}

	FString ParentPath;
	if (!PackageName.Split(TEXT("/"), &ParentPath, &OutAssetName, ESearchCase::CaseSensitive, ESearchDir::FromEnd))
	{
		OutError = FString::Printf(TEXT("Could not resolve package path from unit_path: %s"), *OutUnitPath);
		return false;
	}

	OutPackagePath = ParentPath;
	OutUnitPath = OutPackagePath / OutAssetName + TEXT(".") + OutAssetName;
	return true;
}

static void AddMergeError(TArray<TSharedPtr<FJsonValue>>& Errors, const FString& Path, const FString& Message)
{
	TSharedPtr<FJsonObject> Error = MakeShared<FJsonObject>();
	Error->SetStringField(TEXT("path"), Path);
	Error->SetStringField(TEXT("message"), Message);
	Errors.Add(MakeShared<FJsonValueObject>(Error));
}

static bool IsMergeMetadataField(const FString& FieldName)
{
	static const TSet<FString> MetadataFields = {
		TEXT("success"), TEXT("AssetName"), TEXT("ObjectPath"), TEXT("PackagePath"),
		TEXT("Class"), TEXT("detail"), TEXT("default_detail"), TEXT("default_ignore_policy"),
		TEXT("roots"), TEXT("count"), TEXT("total_scanned"), TEXT("units"),
		TEXT("options"), TEXT("merge_options"), TEXT("export_path"), TEXT("exported_unit"), TEXT("last_report")
	};
	return MetadataFields.Contains(FieldName);
}

static TSharedPtr<FJsonObject> ExtractMergeOptions(const TSharedPtr<FJsonObject>& Root)
{
	if (!Root.IsValid())
	{
		return MakeShared<FJsonObject>();
	}

	const TSharedPtr<FJsonObject>* Options = nullptr;
	if (Root->TryGetObjectField(TEXT("options"), Options) && Options && Options->IsValid())
	{
		return *Options;
	}
	if (Root->TryGetObjectField(TEXT("merge_options"), Options) && Options && Options->IsValid())
	{
		return *Options;
	}
	return MakeShared<FJsonObject>();
}

static TSharedPtr<FJsonObject> ExtractMergeDataObject(const TSharedPtr<FJsonObject>& Root, FString& OutError)
{
	if (!Root.IsValid())
	{
		OutError = TEXT("Merge JSON is not a valid object");
		return nullptr;
	}

	const TSharedPtr<FJsonObject>* Data = nullptr;
	if (Root->TryGetObjectField(TEXT("Data"), Data))
	{
		if (Data && Data->IsValid())
		{
			return *Data;
		}
		OutError = TEXT("'Data' must be an object when provided");
		return nullptr;
	}

	TSharedPtr<FJsonObject> DataObject = MakeShared<FJsonObject>();
	for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Root->Values)
	{
		if (!IsMergeMetadataField(Pair.Key))
		{
			DataObject->SetField(Pair.Key, Pair.Value);
		}
	}
	return DataObject;
}

static bool IsWritableTopLevelField(const FString& FieldName, const TSharedPtr<FJsonObject>& Options, FString& OutError)
{
	const EFieldRole Role = ClassifyTopLevelField(FieldName);
	if (Role == EFieldRole::RuntimeState || Role == EFieldRole::SystemOwned || Role == EFieldRole::Deprecated || Role == EFieldRole::VisibilityControl)
	{
		bool bAllowIgnoredFields = false;
		if (Options.IsValid())
		{
			Options->TryGetBoolField(TEXT("allow_ignored_fields"), bAllowIgnoredFields);
		}
		if (!bAllowIgnoredFields)
		{
			OutError = FString::Printf(TEXT("Field '%s' is %s and is blocked by default merge policy"), *FieldName, *RoleToString(Role));
			return false;
		}
	}
	return true;
}

static TSharedPtr<FJsonValue> CloneJsonValue(const TSharedPtr<FJsonValue>& Value)
{
	if (!Value.IsValid())
	{
		return MakeShared<FJsonValueNull>();
	}
	return Value;
}

static void AddSetPatchForMerge(UObject* Target, const FString& Path, const TSharedPtr<FJsonValue>& Value, const TSharedPtr<FJsonObject>& Options, TArray<TSharedPtr<FJsonObject>>& Patches, TArray<TSharedPtr<FJsonValue>>& Errors)
{
	FResolvedPropertyPath Resolved;
	if (!ResolvePropertyPath(Target, Path, Resolved))
	{
		AddMergeError(Errors, Path, Resolved.Error);
		return;
	}

	bool bIncludeExpectedBefore = true;
	if (Options.IsValid())
	{
		Options->TryGetBoolField(TEXT("expected_before"), bIncludeExpectedBefore);
	}

	TSharedPtr<FJsonObject> Patch = MakeShared<FJsonObject>();
	Patch->SetStringField(TEXT("path"), Path);
	Patch->SetStringField(TEXT("op"), TEXT("set"));
	Patch->SetField(TEXT("value"), CloneJsonValue(Value));
	if (bIncludeExpectedBefore)
	{
		Patch->SetStringField(TEXT("expected_before"), ExportProperty(Resolved.Property, Resolved.ValuePtr));
	}
	Patches.Add(Patch);
}

static void AddAppendPatchForMerge(UObject* Target, const FString& Path, const TSharedPtr<FJsonValue>& Value, const TSharedPtr<FJsonObject>& Options, TArray<TSharedPtr<FJsonObject>>& Patches, TArray<TSharedPtr<FJsonValue>>& Errors)
{
	FResolvedPropertyPath Resolved;
	if (!ResolvePropertyPath(Target, Path, Resolved))
	{
		AddMergeError(Errors, Path, Resolved.Error);
		return;
	}

	FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Resolved.Property);
	if (!ArrayProperty)
	{
		AddMergeError(Errors, Path, TEXT("append can only target an array property"));
		return;
	}

	TSharedPtr<FJsonObject> Patch = MakeShared<FJsonObject>();
	Patch->SetStringField(TEXT("path"), Path);
	Patch->SetStringField(TEXT("op"), TEXT("append"));
	Patch->SetField(TEXT("value"), CloneJsonValue(Value));
	Patches.Add(Patch);
}

static TArray<TSharedPtr<FJsonObject>> BuildUnionMergePatches(UMassBattleAgentConfigDataAsset* Unit, const TSharedPtr<FJsonObject>& MergeRoot, const TSharedPtr<FJsonObject>& Options, TArray<TSharedPtr<FJsonValue>>& Errors)
{
	TArray<TSharedPtr<FJsonObject>> Patches;
	FString Error;
	TSharedPtr<FJsonObject> DataObject = ExtractMergeDataObject(MergeRoot, Error);
	if (!DataObject.IsValid())
	{
		AddMergeError(Errors, TEXT("Data"), Error);
		return Patches;
	}

	bool bReplace = false, bAppend = true, bReset = false;
	if (Options)
	{
		Options->TryGetBoolField(TEXT("replace_arrays"), bReplace);
		Options->TryGetBoolField(TEXT("append_arrays"), bAppend);
		Options->TryGetBoolField(TEXT("null_resets"), bReset);
	}
	TArray<TPair<FString, TSharedPtr<FJsonValue>>> Pending;
	for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : DataObject->Values)
	{
		FString RoleError;
		if (IsWritableTopLevelField(Pair.Key, Options, RoleError)) Pending.Add(Pair);
		else AddMergeError(Errors, Pair.Key, RoleError);
	}
	for (int32 I = 0; I < Pending.Num(); ++I)
	{
		const auto [Path, Value] = Pending[I];
		FResolvedPropertyPath Field;
		if (!ResolvePropertyPath(Unit, Path, Field))
		{
			AddMergeError(Errors, Path, Field.Error);
			continue;
		}
		if (Value->Type == EJson::Object && Field.Property->IsA<FStructProperty>())
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Child : Value->AsObject()->Values)
				Pending.Emplace(Path + TEXT(".") + Child.Key, Child.Value);
		}
		else if (Value->Type == EJson::Array && !bReplace && Field.Property->IsA<FArrayProperty>())
		{
			FScriptArrayHelper Array(CastFieldChecked<FArrayProperty>(Field.Property), Field.ValuePtr);
			int32 Index = 0;
			for (const auto& Child : Value->AsArray())
			{
				if (Array.IsValidIndex(Index)) Pending.Emplace(Path + TEXT(".") + FString::FromInt(Index), Child);
				else if (bAppend) AddAppendPatchForMerge(Unit, Path, Child, Options, Patches, Errors);
				else AddMergeError(Errors, Path, TEXT("Array append disabled"));
				++Index;
			}
		}
		else if (Value->IsNull())
		{
			FResolvedPropertyPath Default;
			if (bReset && ResolvePropertyPath(Unit->GetClass()->GetDefaultObject(), Path, Default))
				AddSetPatchForMerge(Unit, Path, PropertyToJsonValue(Default.Property, Default.ValuePtr, MaxPropertyDepth), Options, Patches, Errors);
			else AddMergeError(Errors, Path, TEXT("Cannot reset field without null_resets and a class default"));
		}
		else AddSetPatchForMerge(Unit, Path, Value, Options, Patches, Errors);
	}
	return Patches;
}

static TArray<TSharedPtr<FJsonValue>> BuildReferencerJson(UObject* Unit, UObject* InternalReferencer = nullptr)
{
	TArray<TSharedPtr<FJsonValue>> RefJson;
	if (!Unit)
	{
		return RefJson;
	}

	IAssetRegistry& Registry = GetAssetRegistry();
	TArray<FName> Referencers;
	Registry.GetReferencers(Unit->GetOutermost()->GetFName(), Referencers);
	for (const FName& Referencer : Referencers)
	{
		if (Referencer == Unit->GetOutermost()->GetFName()) continue;
		if (InternalReferencer && Referencer == InternalReferencer->GetOutermost()->GetFName()) continue;
		RefJson.Add(MakeShared<FJsonValueString>(Referencer.ToString()));
	}
	return RefJson;
}

static FString NormalizeDeleteMode(const TSharedPtr<FJsonObject>& Options)
{
	FString Mode = TEXT("soft");
	if (Options.IsValid())
	{
		Options->TryGetStringField(TEXT("mode"), Mode);
		Options->TryGetStringField(TEXT("delete_mode"), Mode);
	}
	Mode = Mode.ToLower();
	if (Mode == TEXT("permanent"))
	{
		return TEXT("hard");
	}
	return Mode == TEXT("hard") ? TEXT("hard") : TEXT("soft");
}

static bool DeleteUnitAssets(const TSharedPtr<FJsonObject>& DeleteRequest, TSharedPtr<FJsonObject>& OutRoot, FString& OutError)
{
	FString TargetPath;
	FString DeleteMode = TEXT("soft");
	bool bForce = false;
	DeleteRequest->TryGetStringField(TEXT("target_path"), TargetPath);
	DeleteRequest->TryGetStringField(TEXT("delete_mode"), DeleteMode);
	DeleteRequest->TryGetBoolField(TEXT("force"), bForce);
	bool bDeleteExported = false;
	DeleteRequest->TryGetBoolField(TEXT("delete_exported_unit"), bDeleteExported);

	UMassBattleAgentConfigDataAsset* Unit = LoadUnit(TargetPath, OutError);
	if (!Unit)
	{
		return false;
	}

	AMassBattleUnitSource* Source = Unit->GetTypedOuter<AMassBattleUnitSource>();
	UObject* DeleteTarget = Source ? Source->GetSourceAsset() : Unit;
	TArray<TSharedPtr<FJsonValue>> Referencers = BuildReferencerJson(DeleteTarget, Source && bDeleteExported ? Source->ExportedUnit.Get() : nullptr);
	if (Source && bDeleteExported) Referencers.Append(BuildReferencerJson(Source->ExportedUnit, DeleteTarget));
	if (DeleteMode == TEXT("hard") && !bForce && !Referencers.IsEmpty())
	{
		OutError = TEXT("Deletion blocked: assets have external referencers. Check the current referencers.");
		return false;
	}
	TSharedPtr<FJsonObject> Audit = MakeShared<FJsonObject>();
	Audit->SetStringField(TEXT("timestamp_utc"), FDateTime::UtcNow().ToIso8601());
	Audit->SetStringField(TEXT("type"), TEXT("delete_unit"));
	Audit->SetStringField(TEXT("asset_path"), Unit->GetPathName());
	Audit->SetStringField(TEXT("delete_mode"), DeleteMode);
	Audit->SetArrayField(TEXT("referencers"), Referencers);

	OutRoot = MakeSuccess();
	OutRoot->SetStringField(TEXT("asset_path"), Unit->GetPathName());
	OutRoot->SetStringField(TEXT("delete_mode"), DeleteMode);
	OutRoot->SetArrayField(TEXT("referencers"), Referencers);

	if (DeleteMode == TEXT("hard"))
	{
		TArray<UObject*> ObjectsToDelete = { DeleteTarget };
		if (Source && bDeleteExported && Source->ExportedUnit) ObjectsToDelete.Add(Source->ExportedUnit);
		int32 DeletedCount = 0;
		if (bForce)
		{
			DeletedCount = ObjectTools::ForceDeleteObjects(ObjectsToDelete, false);
		}
		else
		{
			DeletedCount = ObjectTools::DeleteObjects(ObjectsToDelete, false);
		}

		const bool bDeleted = DeletedCount >= ObjectsToDelete.Num();
		OutRoot->SetBoolField(TEXT("deleted"), bDeleted);
		OutRoot->SetBoolField(TEXT("moved"), false);
		OutRoot->SetNumberField(TEXT("deleted_count"), DeletedCount);
		Audit->SetBoolField(TEXT("deleted"), bDeleted);
		AppendAuditRecord(Audit);
		if (!bDeleted)
		{
			OutError = FString::Printf(TEXT("ObjectTools deleted %d assets for %s"), DeletedCount, *TargetPath);
			return false;
		}
		return true;
	}

	FString TrashPackagePath;
	FString TrashAssetName;
	DeleteRequest->TryGetStringField(TEXT("trash_package_path"), TrashPackagePath);
	DeleteRequest->TryGetStringField(TEXT("trash_asset_name"), TrashAssetName);
	if (TrashPackagePath.IsEmpty() || TrashAssetName.IsEmpty())
	{
		OutError = TEXT("Soft delete is missing trash_package_path or trash_asset_name");
		return false;
	}

	IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools")).Get();
	TArray<FAssetRenameData> RenameData;
	RenameData.Emplace(DeleteTarget, TrashPackagePath, TrashAssetName);
	if (Source && bDeleteExported && Source->ExportedUnit) RenameData.Emplace(Source->ExportedUnit, TrashPackagePath / TEXT("Generated"), Source->ExportedUnit->GetName());
	const bool bMoved = AssetTools.RenameAssets(RenameData);
	if (!bMoved)
	{
		OutError = FString::Printf(TEXT("Failed to move %s to %s/%s"), *TargetPath, *TrashPackagePath, *TrashAssetName);
		return false;
	}

	OutRoot->SetBoolField(TEXT("deleted"), false);
	OutRoot->SetBoolField(TEXT("moved"), true);
	OutRoot->SetStringField(TEXT("trash_path"), TrashPackagePath / TrashAssetName + TEXT(".") + TrashAssetName);
	Audit->SetBoolField(TEXT("moved"), true);
	Audit->SetStringField(TEXT("trash_path"), TrashPackagePath / TrashAssetName + TEXT(".") + TrashAssetName);
	AppendAuditRecord(Audit);
	return true;
}

static FString EscapeCsv(const FString& In)
{
	FString Out = In;
	Out.ReplaceInline(TEXT("\""), TEXT("\"\""));
	return FString::Printf(TEXT("\"%s\""), *Out);
}

static TArray<FString> GetFallbackExportFields()
{
	return {
		TEXT("StyleType.Index"),
		TEXT("SubType.Index"),
		TEXT("Health.Maximum"),
		TEXT("Health.Current"),
		TEXT("Move.MovementModel"),
		TEXT("Move.XY.MoveSpeed"),
		TEXT("Move.XY.MoveAcceleration"),
		TEXT("Move.XY.AcceptanceRadius"),
		TEXT("Attack.bEnable"),
		TEXT("Attack.Range"),
		TEXT("Attack.CoolDown"),
		TEXT("Attack.DurationPerRound"),
		TEXT("Damage.Damage"),
		TEXT("Damage.DmgRadius"),
		TEXT("Defence.NormalDmgImmune"),
		TEXT("Collider.Radius"),
		TEXT("Collider.Height"),
		TEXT("Collider.Mass")
	};
}

static TArray<FString> GetDefaultExportFields(const TSharedPtr<FJsonObject>& Options)
{
	TArray<FString> Fields = ReadStringArrayField(LoadUnitStyleConfig(Options), TEXT("default_export_fields"));
	return Fields.IsEmpty() ? GetFallbackExportFields() : Fields;
}

static TArray<FString> GetExportFields(const TSharedPtr<FJsonObject>& Options)
{
	TArray<FString> Fields;
	const TArray<TSharedPtr<FJsonValue>>* FieldArray = nullptr;
	if (Options.IsValid() && Options->TryGetArrayField(TEXT("fields"), FieldArray))
	{
		for (const TSharedPtr<FJsonValue>& Value : *FieldArray)
		{
			const FString Field = Value->AsString();
			if (!Field.IsEmpty())
			{
				Fields.Add(Field);
			}
		}
	}
	return Fields.IsEmpty() ? GetDefaultExportFields(Options) : Fields;
}

static TSharedPtr<FJsonObject> BuildFieldSchemaObject(const FString& Path, FProperty* Property, const EFieldRole Role)
{
	TSharedPtr<FJsonObject> Field = MakeShared<FJsonObject>();
	Field->SetStringField(TEXT("path"), Path);
	Field->SetStringField(TEXT("role"), RoleToString(Role));
	Field->SetStringField(TEXT("cpp_type"), Property ? Property->GetCPPType() : FString());
	Field->SetBoolField(TEXT("editable"), Role != EFieldRole::RuntimeState && Role != EFieldRole::SystemOwned && Role != EFieldRole::Deprecated && Role != EFieldRole::VisibilityControl);
	if (Property)
	{
		const FString Tooltip = Property->GetMetaData(TEXT("ToolTip"));
		if (!Tooltip.IsEmpty())
		{
			Field->SetStringField(TEXT("tooltip"), Tooltip);
		}
	}
	return Field;
}

static void AddSchemaFieldsRecursive(TArray<TSharedPtr<FJsonValue>>& OutFields, UStruct* Struct, const FString& Prefix, EFieldRole Role, int32 Depth)
{
	if (!Struct || Depth < 0)
	{
		return;
	}

	for (TFieldIterator<FProperty> It(Struct); It; ++It)
	{
		FProperty* Property = *It;
		const FString Name = Property->GetName();
		if (ShouldSkipNestedField(Name))
		{
			continue;
		}

		const FString Path = Prefix.IsEmpty() ? Name : Prefix + TEXT(".") + Name;
		OutFields.Add(MakeShared<FJsonValueObject>(BuildFieldSchemaObject(Path, Property, Role)));

		if (FStructProperty* StructProperty = CastField<FStructProperty>(Property))
		{
			AddSchemaFieldsRecursive(OutFields, StructProperty->Struct, Path, Role, Depth - 1);
		}
	}
}

static void AddObjectClassFilter(FARFilter& Filter, UClass* Class)
{
	if (Class)
	{
		Filter.ClassPaths.Add(Class->GetClassPathName());
	}
}

} // namespace MassBattleUnitMCP

using namespace MassBattleUnitMCP;

FString UMassBattleUnitMCPApi::DestroySourceUnit(AMassBattleUnitSource* Source)
{
	if (!Source || !Source->GetSourceAsset() || !Source->ExportedUnit)
		return MakeErrorJson(TEXT("Source has no exported unit."));
	Source = AMassBattleUnitSource::Resolve(Source->GetSourceAsset());
	UMassBattleAgentConfigDataAsset* Exported = Source->ExportedUnit;
	if (!BuildReferencerJson(Exported, Source->GetSourceAsset()).IsEmpty())
		return MakeErrorJson(TEXT("Deletion blocked: exported unit has external referencers."));
	const FString UnitPath = Exported->GetPathName();
	Source->Modify();
	Source->ExportedUnit = nullptr;
	FString Error;
	if (!SaveAsset(Source->GetSourceAsset(), Error))
	{
		Source->ExportedUnit = Exported;
		return MakeErrorJson(Error);
	}
	GetAssetRegistry().ScanModifiedAssetFiles({ FPackageName::LongPackageNameToFilename(
		Source->GetSourceAsset()->GetOutermost()->GetName(), FPackageName::GetAssetPackageExtension()) });
	const FString Result = MCP_UnitDelete(UnitPath, TEXT("{\"mode\":\"hard\",\"dry_run\":false}"));
	const TSharedPtr<FJsonObject> Response = ParseObject(Result);
	if (!Response.IsValid() || !Response->GetBoolField(TEXT("success")))
		Source->ExportedUnit = Exported;
	Source->LastReport = Result;
	Source->MarkPackageDirty();
	if (!SaveAsset(Source->GetSourceAsset(), Error)) return MakeErrorJson(Error);
	return Result;
}

// Release glTF uses +Z forward, +Y up. Interchange maps these to UE +Y and +Z.
// Express the imported scene in the unit's +X forward, +Z up frame once.
static FTransform ReleaseToUnitSpace()
{
	return FTransform(FQuat::FindBetweenNormals(FVector::RightVector, FVector::ForwardVector));
}

static FString UnitSceneFolder(const AMassBattleUnitSource* Source, const FString& Digest)
{
	return FPackageName::GetLongPackagePath(Source->ExportPath) / TEXT("Model") / TEXT("XForward") / Digest;
}

static bool IsSourceModelCurrent(AMassBattleUnitSource* Source, const FString& Digest)
{
	if (!Source->Model->GetChildActorClass() || !Source->UnitData || !Source->ExportedUnit) return false;
	const auto* SceneBP = Cast<UBlueprint>(Source->Model->GetChildActorClass()->ClassGeneratedBy);
	if (!SceneBP || !SceneBP->SimpleConstructionScript->FindSCSNode(TEXT("ModelSpace"))) return false;
	if (!Source->Model->GetRelativeTransform().Equals(FTransform::Identity) ||
		Source->Body->GetStaticMesh() || Source->Turret->GetStaticMesh() || Source->Barrel->GetStaticMesh()) return false;
	auto* BP = CastChecked<UBlueprint>(Source->GetSourceAsset());
	for (auto* Node : BP->SimpleConstructionScript->GetAllNodes())
		if (Node->ComponentTemplate->IsA<UMeshComponent>()) return false;
	return Source->SourceModelDigest == Digest &&
		Source->Model->GetChildActorClass()->GetOutermost()->GetName() == (UnitSceneFolder(Source, Digest) / TEXT("BP_Scene")) &&
		Source->UnitData->Visualize.Transform.GetRotation().IsIdentity() &&
		Source->ExportedUnit->Visualize.Transform.GetRotation().IsIdentity() &&
		FSoftObjectPath(Source->Model->GetChildActorClass().Get()) == Source->UnitData->Visualize.SoftBindingActorClass.ToSoftObjectPath() &&
		!Source->UnitData->Visualize.SoftBindingActorClass.IsNull() &&
		Source->UnitData->Visualize.SoftBindingActorClass == Source->ExportedUnit->Visualize.SoftBindingActorClass;
}

static FInstancedStruct* FindSingleTurret(UMassBattleAgentConfigDataAsset& Unit)
{
	return Unit.ExtraData.MutableSharedFragments.FindByPredicate([](const FInstancedStruct& Entry)
	{
		return Entry.GetScriptStruct() == FMBSTSingleTurretShared::StaticStruct();
	});
}

static bool NeedsStaticVATDefault(UMaterialInstanceConstant* Material, int32 UVChannels)
{
	const auto IsEnabled = [Material](FName Parameter)
	{
		return UMaterialEditingLibrary::GetMaterialInstanceStaticSwitchParameterValue(Material, Parameter)
			|| UMaterialEditingLibrary::GetMaterialInstanceStaticSwitchParameterValue(Material, Parameter, EMaterialParameterAssociation::LayerParameter);
	};
	if (!IsEnabled(TEXT("UseVAT"))) return false;
	if (UVChannels == 0) return true;

	const bool bIsCSBase = Material->GetBaseMaterial()
		&& Material->GetBaseMaterial()->GetName().Contains(TEXT("M_VATMaster_CS"));

	const FName LookupUVs[] = { MassBattleATTParamNames::UseUV0, MassBattleATTParamNames::UseUV1,
		MassBattleATTParamNames::UseUV2, MassBattleATTParamNames::UseUV3 };
	bool bHasLookupSelection = false;
	for (int32 Channel = 0; Channel < UE_ARRAY_COUNT(LookupUVs); ++Channel)
	{
		if (!IsEnabled(LookupUVs[Channel])) continue;
		bHasLookupSelection = true;
		if (Channel >= UVChannels) return true;
	}
	if (!bHasLookupSelection && UVChannels < 2)
	{
		return true;
	}

	if (!bIsCSBase)
	{
		auto HasRealTex = [Material](const FName TexName) -> bool
		{
			for (const FMaterialParameterInfo& Info : {
				FMaterialParameterInfo(TexName, EMaterialParameterAssociation::GlobalParameter),
				FMaterialParameterInfo(TexName, EMaterialParameterAssociation::LayerParameter, 0) })
			{
				UTexture* Tex = nullptr;
				if (Material->GetTextureParameterValue(Info, Tex) && Tex)
				{
					const FString Path = Tex->GetPathName();
					if (!Path.Contains(TEXT("DefaultTexture")) && !Path.Contains(TEXT("Tex_PlaceHolder")))
					{
						return true;
					}
				}
			}
			return false;
		};
		if (!HasRealTex(MassBattleATTParamNames::BonePositionTexture)
			&& !HasRealTex(MassBattleATTParamNames::VertexPositionTexture)
			&& !HasRealTex(TEXT("PositionTexture")))
		{
			return true;
		}

		bool bNonZeroSizeBBox = false;
		for (const FMaterialParameterInfo& Info : {
			FMaterialParameterInfo(MassBattleATTParamNames::SizeBBox, EMaterialParameterAssociation::GlobalParameter),
			FMaterialParameterInfo(MassBattleATTParamNames::SizeBBox, EMaterialParameterAssociation::LayerParameter, 0) })
		{
			FLinearColor Size = FLinearColor::Black;
			if (Material->GetVectorParameterValue(Info, Size))
			{
				if (FMath::Abs(Size.R) >= 1e-6f || FMath::Abs(Size.G) >= 1e-6f || FMath::Abs(Size.B) >= 1e-6f)
				{
					bNonZeroSizeBBox = true;
					break;
				}
			}
		}
		if (!bNonZeroSizeBBox)
		{
			return true;
		}
	}

	return false;
}

// Values projected into a baked renderer are expressed in different units on the BP.
static bool IsRenderInput(const FString& Path)
{
	return Path == TEXT("Scaling.Scale") || Path == TEXT("Visualize.RendererClass")
		|| Path.StartsWith(TEXT("Visualize.Transform")) || Path == TEXT("Collider.Radius") || Path == TEXT("Collider.Height");
}

static bool BakeSourceRenderScale(UMassBattleAgentConfigDataAsset& Unit, const FString& Destination, TSet<FString>* Changes,
	TArray<UObject*>& AssetsToSave, FString& Error)
{
	const float UnitScale = Unit.Scaling.Scale;
	const FVector3f RenderScale = Unit.Visualize.Transform.GetScale3D() * UnitScale;
	const bool bIdentityScale = UnitScale == 1.0f && RenderScale == FVector3f::OneVector;
	if (!FMath::IsFinite(UnitScale) || UnitScale <= 0.0f || RenderScale.ContainsNaN()
		|| RenderScale.X <= 0.0 || !RenderScale.IsUniform())
	{
		Error = TEXT("Baking render scale requires a positive uniform scale.");
		return false;
	}

	UClass* SourceClass = Unit.Visualize.RendererClass.LoadSynchronous();
	UBlueprint* SourceBlueprint = SourceClass ? Cast<UBlueprint>(SourceClass->ClassGeneratedBy) : nullptr;
	const AMassBattleAgentRenderer* SourceRenderer = SourceClass ? SourceClass->GetDefaultObject<AMassBattleAgentRenderer>() : nullptr;
	UStaticMesh* SourceMesh = SourceRenderer ? SourceRenderer->AgentMesh.Get() : nullptr;
	const FMeshDescription* SourceLOD = SourceMesh ? SourceMesh->GetMeshDescription(0) : nullptr;
	if (!SourceBlueprint || !SourceLOD)
	{
		if (bIdentityScale) return true;
		Error = TEXT("Baking render scale requires a renderer Blueprint with editable mesh geometry.");
		return false;
	}

	const int32 UVChannels = FStaticMeshConstAttributes(*SourceLOD).GetVertexInstanceUVs().GetNumChannels();
	TSet<UMaterialInstanceConstant*> StaticVATMaterials;
	for (const FStaticMaterial& Slot : SourceMesh->GetStaticMaterials())
	{
		if (UMaterialInstanceConstant* Material = Cast<UMaterialInstanceConstant>(Slot.MaterialInterface))
		{
			if (NeedsStaticVATDefault(Material, UVChannels)) StaticVATMaterials.Add(Material);
		}
	}
	if (bIdentityScale && StaticVATMaterials.IsEmpty()) return true;

	const FString RendererPackage = SourceBlueprint->GetOutermost()->GetName();
	// English unit folders own their outputs. Reuse them regardless of source name or scale.
	const bool bUnitFolder = Destination.StartsWith(TEXT("/Game/Unit/")) && Destination.EndsWith(TEXT("/Unit"));
	const FString Folder = FPackageName::GetLongPackagePath(Destination);
	const bool bShared = bUnitFolder && RendererPackage == Folder / TEXT("Renderer");
	const FString Name = FPackageName::GetShortName(Destination);
	IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools")).Get();
	auto FindOrDuplicate = [&](UObject* Original, const FString& Suffix) -> UObject*
	{
		FString AssetName = Name + Suffix;
		if (bUnitFolder)
		{
			if (Original == SourceMesh) AssetName = bShared ? TEXT("SM_Baked") : TEXT("SM");
			else if (Original == SourceBlueprint) AssetName = bShared ? TEXT("Renderer_Baked") : TEXT("Renderer");
			else AssetName = TEXT("MI") + Suffix;
		}
		UObject* Existing = LoadObject<UObject>(nullptr, *(Folder / AssetName + TEXT(".") + AssetName));
		return Existing ? Existing : AssetTools.DuplicateAsset(AssetName, Folder, Original);
	};

	UStaticMesh* Mesh = Cast<UStaticMesh>(FindOrDuplicate(SourceMesh, TEXT("_BakedScaleMesh")));
	UBlueprint* RendererBlueprint = Cast<UBlueprint>(FindOrDuplicate(SourceBlueprint, TEXT("_BakedScaleRenderer")));
	AMassBattleAgentRenderer* Renderer = RendererBlueprint && RendererBlueprint->GeneratedClass
		? RendererBlueprint->GeneratedClass->GetDefaultObject<AMassBattleAgentRenderer>() : nullptr;
	if (!Mesh || Mesh == SourceMesh || !Renderer || Renderer == SourceRenderer)
	{
		Error = TEXT("Could not create the baked mesh and renderer outputs.");
		return false;
	}

	const double Scale = RenderScale.X;
	Mesh->Modify();
	auto ScaleDescription = [Scale](const FMeshDescription& Input)
	{
		FMeshDescription Output(Input);
		FStaticMeshOperations::ApplyTransform(Output, FTransform(FQuat::Identity, FVector::ZeroVector, FVector(Scale)));
		return Output;
	};
	Mesh->SetNumSourceModels(SourceMesh->GetNumSourceModels());
	for (int32 LOD = 0; LOD < SourceMesh->GetNumSourceModels(); ++LOD)
	{
		const FStaticMeshSourceModel& Input = SourceMesh->GetSourceModel(LOD);
		FStaticMeshSourceModel& Output = Mesh->GetSourceModel(LOD);
		Output.BuildSettings = Input.BuildSettings;
		Output.ReductionSettings = Input.ReductionSettings;
		Output.ScreenSize = Input.ScreenSize;
		if (const FMeshDescription* Description = SourceMesh->GetMeshDescription(LOD))
		{
			Mesh->CreateMeshDescription(LOD, ScaleDescription(*Description));
			Mesh->CommitMeshDescription(LOD);
		}
		else
		{
			Mesh->ClearMeshDescription(LOD);
		}
	}
	if (const FMeshDescription* HiRes = SourceMesh->GetHiResMeshDescription())
	{
		Mesh->GetHiResSourceModel().BuildSettings = SourceMesh->GetHiResSourceModel().BuildSettings;
		Mesh->CreateHiResMeshDescription(ScaleDescription(*HiRes));
		Mesh->CommitHiResMeshDescription();
	}
	Mesh->SetPositiveBoundsExtension(SourceMesh->GetPositiveBoundsExtension() * Scale);
	Mesh->SetNegativeBoundsExtension(SourceMesh->GetNegativeBoundsExtension() * Scale);
	if (const UBodySetup* SourceBody = SourceMesh->GetBodySetup())
	{
		UBodySetup* Body = DuplicateObject<UBodySetup>(SourceBody, Mesh);
		Body->RescaleSimpleCollision(SourceBody->BuildScale3D * Scale);
		Body->InvalidatePhysicsData();
		Mesh->SetBodySetup(Body);
	}
	Mesh->Sockets.Reset();
	for (const UStaticMeshSocket* SourceSocket : SourceMesh->Sockets)
	{
		if (!SourceSocket) continue;
		UStaticMeshSocket* Socket = DuplicateObject<UStaticMeshSocket>(SourceSocket, Mesh);
		Socket->RelativeLocation *= Scale;
		Socket->RelativeScale *= Scale;
		Mesh->Sockets.Add(Socket);
	}

	const TArray<FStaticMaterial> PreviousMaterials = Mesh->GetStaticMaterials();
	Mesh->SetStaticMaterials(SourceMesh->GetStaticMaterials());
	TMap<UMaterialInterface*, UMaterialInterface*> BakedMaterials;
	for (int32 Slot = 0; Slot < SourceMesh->GetStaticMaterials().Num(); ++Slot)
	{
		UMaterialInstanceConstant* SourceMaterial = Cast<UMaterialInstanceConstant>(
			SourceMesh->GetStaticMaterials()[Slot].MaterialInterface);
		if (!SourceMaterial) continue;
		const bool bStaticVAT = StaticVATMaterials.Contains(SourceMaterial);
		TArray<TPair<FMaterialParameterInfo, FLinearColor>, TInlineAllocator<4>> DecodedBounds;
		for (const FMaterialParameterInfo& Parameter : {
			FMaterialParameterInfo(MassBattleATTParamNames::MinBBox),
			FMaterialParameterInfo(MassBattleATTParamNames::SizeBBox),
			FMaterialParameterInfo(MassBattleATTParamNames::MinBBox, EMaterialParameterAssociation::LayerParameter, 0),
			FMaterialParameterInfo(MassBattleATTParamNames::SizeBBox, EMaterialParameterAssociation::LayerParameter, 0) })
		{
			FLinearColor Bounds;
			if (!bStaticVAT && SourceMaterial->GetVectorParameterValue(Parameter, Bounds))
			{
				// VAT textures store normalized positions. Scale their decoded bounds with the mesh.
				Bounds.R *= Scale;
				Bounds.G *= Scale;
				Bounds.B *= Scale;
				DecodedBounds.Emplace(Parameter, Bounds);
			}
		}
		if (!bStaticVAT && DecodedBounds.IsEmpty()) continue;
		UMaterialInstanceConstant* Material = nullptr;
		if (bUnitFolder && PreviousMaterials.IsValidIndex(Slot))
		{
			auto* Previous = Cast<UMaterialInstanceConstant>(PreviousMaterials[Slot].MaterialInterface);
			if (Previous && Previous != SourceMaterial && Previous->GetOutermost()->GetName().StartsWith(Folder / TEXT("Material/")))
				Material = Previous;
		}
		if (!Material)
			Material = Cast<UMaterialInstanceConstant>(FindOrDuplicate(SourceMaterial, FString::Printf(TEXT("_BakedScaleMaterial_%d"), Slot)));
		if (!Material || Material == SourceMaterial)
		{
			Error = TEXT("Could not create the baked VAT material output.");
			return false;
		}
		Material->Modify();
		UMaterialEditingLibrary::ClearAllMaterialInstanceParameters(Material);
		Material->SetParentEditorOnly(SourceMaterial);
		for (const auto& Bounds : DecodedBounds)
		{
			Material->SetVectorParameterValueEditorOnly(Bounds.Key, Bounds.Value);
		}
		for (const EMaterialParameterAssociation Association : { EMaterialParameterAssociation::GlobalParameter, EMaterialParameterAssociation::LayerParameter })
		{
			const bool bUseVAT = !bStaticVAT && UMaterialEditingLibrary::GetMaterialInstanceStaticSwitchParameterValue(SourceMaterial, TEXT("UseVAT"), Association);
			if (UMaterialEditingLibrary::GetMaterialInstanceStaticSwitchParameterValue(Material, TEXT("UseVAT"), Association) != bUseVAT)
			{
				UMaterialEditingLibrary::SetMaterialInstanceStaticSwitchParameterValue(Material, TEXT("UseVAT"), bUseVAT, Association);
			}
			if (!bStaticVAT)
			{
				for (const FName SwitchName : {
					MassBattleATTParamNames::BoneMode,
					MassBattleATTParamNames::VertMode,
					MassBattleATTParamNames::SpriteMode,
					MassBattleATTParamNames::ISKMMode })
				{
					const bool bSwitchVal = UMaterialEditingLibrary::GetMaterialInstanceStaticSwitchParameterValue(SourceMaterial, SwitchName, Association);
					if (UMaterialEditingLibrary::GetMaterialInstanceStaticSwitchParameterValue(Material, SwitchName, Association) != bSwitchVal)
					{
						UMaterialEditingLibrary::SetMaterialInstanceStaticSwitchParameterValue(Material, SwitchName, bSwitchVal, Association);
					}
				}
			}
		}
		UMaterialEditingLibrary::UpdateMaterialInstance(Material);
		Material->PostEditChange();
		AssetsToSave.Add(Material);
		Mesh->SetMaterial(Slot, Material);
		BakedMaterials.Add(SourceMaterial, Material);
	}
	if (!UMBSTSingleTurretEditorLibrary::BakeExportedLayout(&Unit, Mesh, RenderScale.X, AssetsToSave, Error)) return false;
	if (Changes)
		if (const auto* Turret = FindSingleTurret(Unit))
			Changes->Add(FString::Printf(TEXT("ExtraData.MutableSharedFragments.%d"), int32(Turret - Unit.ExtraData.MutableSharedFragments.GetData())));
	Mesh->PostEditChange();
	FStaticMeshCompilingManager::Get().FinishCompilation({ Mesh });
	RendererBlueprint->Modify();
	Renderer->Modify();
	Renderer->AgentMesh = Mesh;
	Renderer->NiagaraSystemAsset = SourceRenderer->NiagaraSystemAsset;
	Renderer->BoneAnimDataAsset = SourceRenderer->BoneAnimDataAsset;
	Renderer->ExtraBoneStreams = SourceRenderer->ExtraBoneStreams;
	const auto GetBakedMaterial = [&BakedMaterials](UMaterialInterface* Original)
	{
		UMaterialInterface* const* Baked = BakedMaterials.Find(Original);
		return Baked ? *Baked : Original;
	};
	Renderer->BoneBaseMaterial = GetBakedMaterial(SourceRenderer->BoneBaseMaterial.Get());
	Renderer->BoneRendererMaterials = SourceRenderer->BoneRendererMaterials;
	for (FMassBattleBoneRendererMaterials& Sections : Renderer->BoneRendererMaterials)
	{
		if (Sections.bStaticMaterials) continue;
		for (TObjectPtr<UMaterialInterface>& Material : Sections.SectionMaterials)
		{
			Material = GetBakedMaterial(Material.Get());
		}
	}
	FBlueprintEditorUtils::MarkBlueprintAsModified(RendererBlueprint);
	FKismetEditorUtilities::CompileBlueprint(RendererBlueprint);
	AssetsToSave.Add(Mesh);
	AssetsToSave.Add(RendererBlueprint);
	Unit.Visualize.RendererClass = RendererBlueprint->GeneratedClass.Get();
	Unit.Visualize.Transform.SetScale3D(FVector3f::OneVector);
	Unit.Collider.Radius *= UnitScale;
	Unit.Collider.Height *= UnitScale;
	if (Scale != 1.0)
	{
		const FName TransformField = GET_MEMBER_NAME_CHECKED(FFxConfig, Transform);
		const UScriptStruct* TransformType = FindFProperty<FStructProperty>(FFxConfig::StaticStruct(), TransformField)->Struct;
		for (TPropertyValueIterator<FStructProperty> Child(Unit.GetClass(), &Unit); Child; ++Child)
		{
			const auto [Property, Value] = *Child;
			const UScriptStruct* Node = Property->Struct;

			const FStructProperty* Transform = FindFProperty<FStructProperty>(Node, TransformField);
			if (!Transform || Transform->Struct != TransformType) continue;
			if (const FEnumProperty* Origin = FindFProperty<FEnumProperty>(Node, TEXT("SpawnOrigin")))
			{
				const int64 ValueOfOrigin = Origin->GetUnderlyingProperty()->GetSignedIntPropertyValue(Origin->ContainerPtrToValuePtr<void>(Value));
				if ((Origin->GetEnum() == StaticEnum<ESpawnOrigin>() && ValueOfOrigin == int64(ESpawnOrigin::AtTarget))
					|| (Origin->GetEnum() == StaticEnum<EPlaySoundOrigin_Attack>() && ValueOfOrigin == int64(EPlaySoundOrigin_Attack::PlaySound3D_AtTarget)))
				{
					continue;
				}
			}

			FTransform3f& Mount = *Transform->ContainerPtrToValuePtr<FTransform3f>(const_cast<void*>(Value));
			// Visualize also has a Transform field, but its scale is already in the mesh.
			if (&Mount == &Unit.Visualize.Transform) continue;
			if (Changes)
			{
				FString Field = Child.GetPropertyPathDebugString();
				Field.ReplaceInline(TEXT("["), TEXT("."));
				Field.ReplaceInline(TEXT("]"), TEXT(""));
				Changes->Add(Field + TEXT(".Transform"));
			}
			Mount.ScaleTranslation(FVector3f(Scale));
			Mount.SetScale3D(Mount.GetScale3D() * UnitScale);
		}
	}
	Unit.Scaling.Scale = 1.0f;
	return true;
}

static TSharedPtr<FJsonObject> NoUnitChange(UObject* DestinationUnit)
{
	auto Result = MakeSuccess();
	Result->SetStringField(TEXT("asset_path"), DestinationUnit->GetPathName());
	Result->SetBoolField(TEXT("saved"), false);
	Result->SetBoolField(TEXT("model_reimported"), false);
	Result->SetBoolField(TEXT("vat_rebaked"), false);
	Result->SetBoolField(TEXT("render_scale_baked"), false);
	Result->SetArrayField(TEXT("applied_diff"), {});
	return Result;
}

static UObject* SourceGeometry(UMeshComponent* Component)
{
	if (auto* Skinned = Cast<USkeletalMeshComponent>(Component)) return Skinned->GetSkeletalMeshAsset();
	if (auto* Static = Cast<UStaticMeshComponent>(Component)) return Static->GetStaticMesh();
	return nullptr;
}

static TArray<UMeshComponent*> ModelGeometry(AActor* Actor)
{
	TArray<UMeshComponent*> Result;
	Actor->GetComponents(Result, true);
	Result.RemoveAll([](UMeshComponent* C) { return !SourceGeometry(C) || C->IsVisualizationComponent(); });
	return Result;
}

static FString VerifyModel(const TArray<UMeshComponent*>& Parts, AActor* Output, const FTransform& SourceSpace = FTransform::Identity)
{
	if (!Output || Parts.IsEmpty()) return TEXT("The model could not be instantiated.");
	auto Remaining = ModelGeometry(Output);
	for (auto* Part : Parts)
	{
		const int32 Index = Remaining.IndexOfByPredicate([&](UMeshComponent* Copy)
		{
			return SourceGeometry(Part) == SourceGeometry(Copy) &&
				(Part->GetComponentTransform() * SourceSpace).Equals(Copy->GetComponentTransform()) &&
				Part->GetMaterials() == Copy->GetMaterials() &&
				Part->IsVisible() == Copy->IsVisible() && Part->bHiddenInGame == Copy->bHiddenInGame &&
				Part->GetAttachSocketName() == Copy->GetAttachSocketName();
		});
		if (Index == INDEX_NONE)
		{
			for (auto* Copy : Remaining)
				if (SourceGeometry(Part) == SourceGeometry(Copy))
					return FString::Printf(TEXT("%s differs. Source %s, output %s, materials equal %d, visibility equal %d, socket equal %d"),
						*Part->GetPathName(), *Part->GetComponentTransform().ToString(), *Copy->GetComponentTransform().ToString(),
						Part->GetMaterials() == Copy->GetMaterials(), Part->IsVisible() == Copy->IsVisible(), Part->GetAttachSocketName() == Copy->GetAttachSocketName());
			return TEXT("Missing scene component: ") + Part->GetPathName();
		}
		Remaining.RemoveAtSwap(Index);
	}
	return Remaining.IsEmpty() ? FString() : TEXT("Extra rendered component: ") + Remaining[0]->GetName();
}

static void AttachWeaponNodesToSocket(UBlueprint* Visual)
{
	if (!Visual || !Visual->SimpleConstructionScript || !Visual->GeneratedClass) return;
	USimpleConstructionScript* SCS = Visual->SimpleConstructionScript.Get();
	USCS_Node* SkelNode = nullptr;
	FName AttachBoneName = NAME_None;
	static const FName BoneCandidates[] = { FName(TEXT("WeaponContainer")), FName(TEXT("Bip001-R-Hand")) };
	for (USCS_Node* Node : SCS->GetAllNodes())
	{
		const auto* SkTmpl = Node ? Cast<USkeletalMeshComponent>(Node->ComponentTemplate) : nullptr;
		const USkeletalMesh* SkMesh = SkTmpl ? SkTmpl->GetSkeletalMeshAsset() : nullptr;
		if (!SkMesh) continue;
		const FReferenceSkeleton& RefSkel = SkMesh->GetRefSkeleton();
		for (const FName Candidate : BoneCandidates)
		{
			if (RefSkel.FindBoneIndex(Candidate) != INDEX_NONE)
			{
				SkelNode = Node;
				AttachBoneName = Candidate;
				break;
			}
		}
		if (SkelNode) break;
	}
	if (!SkelNode || AttachBoneName.IsNone()) return;

	// Collect weapon root nodes (Equipment_Actor / Weapon_Actor) not yet attached to SkelNode
	TArray<USCS_Node*> WeaponNodes;
	for (USCS_Node* Node : SCS->GetAllNodes())
	{
		if (!Node || Node == SkelNode || Node->AttachToName == AttachBoneName) continue;
		const FString VarName = Node->GetVariableName().ToString();
		if (VarName.Contains(TEXT("Equipment_Actor"), ESearchCase::IgnoreCase)
			|| VarName.Contains(TEXT("Weapon_Actor"), ESearchCase::IgnoreCase))
		{
			if (!Node->IsChildOf(SkelNode) && !SkelNode->IsChildOf(Node))
			{
				WeaponNodes.Add(Node);
			}
		}
	}
	if (WeaponNodes.IsEmpty()) return;

	// Spawn a transient preview to measure exact world transforms (RefPose vs Idle-Pose)
	FPreviewScene TempScene{FPreviewScene::ConstructionValues()};
	FActorSpawnParameters Spawn;
	Spawn.ObjectFlags = RF_Transient;
	Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AActor* Preview = TempScene.GetWorld()->SpawnActor<AActor>(Visual->GeneratedClass, FTransform::Identity, Spawn);
	if (!Preview) return;

	USkeletalMeshComponent* SkComp = nullptr;
	for (USkeletalMeshComponent* C : TInlineComponentArray<USkeletalMeshComponent*>(Preview))
	{
		if (C && C->GetSkeletalMeshAsset() && C->GetSkeletalMeshAsset()->GetRefSkeleton().FindBoneIndex(AttachBoneName) != INDEX_NONE)
		{
			SkComp = C;
			break;
		}
	}
	if (!SkComp) return;

	const FReferenceSkeleton& RefSkel = SkComp->GetSkeletalMeshAsset()->GetRefSkeleton();
	const int32 BoneIdx = RefSkel.FindBoneIndex(AttachBoneName);
	FTransform BoneRefCS = FTransform::Identity;
	for (int32 Cur = BoneIdx; Cur != INDEX_NONE; Cur = RefSkel.GetParentIndex(Cur))
	{
		BoneRefCS = BoneRefCS * RefSkel.GetRefBonePose()[Cur];
	}
	const FTransform BoneRefWorld = BoneRefCS * SkComp->GetComponentTransform();
	SkComp->RefreshBoneTransforms();
	const FTransform BoneCurWorld = SkComp->GetSocketTransform(AttachBoneName, RTS_World);

	bool bModified = false;
	for (USCS_Node* WeaponNode : WeaponNodes)
	{
		const FString VarName = WeaponNode->GetVariableName().ToString();
		USceneComponent* PreviewComp = nullptr;
		for (USceneComponent* C : TInlineComponentArray<USceneComponent*>(Preview))
		{
			if (C && C->GetName().StartsWith(VarName))
			{
				PreviewComp = C;
				break;
			}
		}
		auto* WeaponTmpl = Cast<USceneComponent>(WeaponNode->ComponentTemplate);
		if (!PreviewComp || !WeaponTmpl) continue;

		const FTransform WWorld = PreviewComp->GetComponentTransform();
		const double DistRef = FVector::Dist(WWorld.GetLocation(), BoneRefWorld.GetLocation());
		const double DistCur = FVector::Dist(WWorld.GetLocation(), BoneCurWorld.GetLocation());
		const FTransform& BasisBone = (DistRef <= DistCur) ? BoneRefWorld : BoneCurWorld;
		const FTransform RelToSocket = WWorld.GetRelativeTransform(BasisBone);

		if (USCS_Node* OldParent = SCS->FindParentNode(WeaponNode))
		{
			OldParent->RemoveChildNode(WeaponNode, false);
		}
		else
		{
			SCS->RemoveNode(WeaponNode, false);
		}
		SkelNode->AddChildNode(WeaponNode);
		WeaponNode->AttachToName = AttachBoneName;
		WeaponTmpl->SetRelativeTransform(RelToSocket);
		bModified = true;
	}
	if (bModified)
	{
		Visual->Modify();
		FKismetEditorUtilities::CompileBlueprint(Visual);
	}
}

static void SyncSourceMuzzleFromScene(AMassBattleUnitSource* Source, UBlueprint* Visual)
{
	if (!Source || !Source->Muzzle || !Visual || !Visual->GeneratedClass || FindSingleTurret(*Source->UnitData)) return;
	FPreviewScene TempScene{FPreviewScene::ConstructionValues()};
	FActorSpawnParameters Spawn;
	Spawn.ObjectFlags = RF_Transient;
	Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AActor* Preview = TempScene.GetWorld()->SpawnActor<AActor>(Visual->GeneratedClass, FTransform::Identity, Spawn);
	if (!Preview) return;

	FTransform MuzzleWorld;
	bool bFound = false;
	for (USceneComponent* C : TInlineComponentArray<USceneComponent*>(Preview))
	{
		if (!C) continue;
		const FString Name = C->GetName();
		if (Name.StartsWith(TEXT("FX_Muzzle")) || Name.StartsWith(TEXT("Muzzle")))
		{
			MuzzleWorld = C->GetComponentTransform();
			bFound = true;
			if (Name.StartsWith(TEXT("FX_Muzzle"))) break;
		}
	}
	if (!bFound)
	{
		for (USkeletalMeshComponent* Sk : TInlineComponentArray<USkeletalMeshComponent*>(Preview))
		{
			if (!Sk) continue;
			for (const FName Sock : { FName(TEXT("FX_Muzzle")), FName(TEXT("Muzzle")) })
			{
				if (Sk->DoesSocketExist(Sock))
				{
					MuzzleWorld = Sk->GetSocketTransform(Sock, RTS_World);
					bFound = true;
					break;
				}
			}
			if (bFound) break;
		}
	}
	if (bFound)
	{
		Source->Modify();
		if (Source->TurretPivot) Source->TurretPivot->SetRelativeTransform(FTransform::Identity);
		if (Source->BarrelPivot) Source->BarrelPivot->SetRelativeTransform(FTransform::Identity);
		Source->Muzzle->SetRelativeTransform(FTransform(MuzzleWorld.GetRotation(), MuzzleWorld.GetLocation(), FVector::OneVector));
	}
}

static FString ExportSceneModel(AMassBattleUnitSource* Source, TArray<UObject*>& Assets, TSet<FString>* Changes)
{
	FPreviewScene Scene{FPreviewScene::ConstructionValues()};
	FActorSpawnParameters Spawn;
	Spawn.ObjectFlags = RF_Transient;
	Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	auto* Input = Scene.GetWorld()->SpawnActor<AActor>(Source->GetClass(), FTransform::Identity, Spawn);
	if (!Input) return TEXT("Cannot instantiate the source BP.");
	auto Parts = ModelGeometry(Input);
	if (Parts.IsEmpty()) return TEXT("No renderable components in the source BP.");
	UClass* VisualClass = Source->Model->GetChildActorClass();
	UBlueprint* Visual = VisualClass ? Cast<UBlueprint>(VisualClass->ClassGeneratedBy) : nullptr;
	if (!Visual || !VisualClass || !VisualClass->IsChildOf(AMassBattleSceneModel::StaticClass()) || Visual->Status == BS_Error)
		return TEXT("Invalid scene BP for Mass.");
	auto* Defaults = VisualClass->GetDefaultObject<AMassBattleSceneModel>();
	Defaults->Modify();
	Defaults->SceneAnimation = FindSingleTurret(*Source->UnitData) ? UMBSTSceneAnimInstance::StaticClass() : nullptr;
	Defaults->Clips.Reset();
	for (auto* Part : Parts)
	{
		auto* Mesh = Cast<USkeletalMesh>(SourceGeometry(Part));
		if (!Mesh) continue;
		auto Clips = UMassBattleFuncLibEd::FindAndFillAnimSequences(Mesh, {},
			FPackageName::GetLongPackagePath(Mesh->GetOutermost()->GetName()), FString());
		auto Add = [&](EAnimState State, const TArray<TObjectPtr<UAnimSequence>>& Sequences)
		{
			for (UAnimSequence* Sequence : Sequences)
			{
				auto& Entry = Defaults->Clips.AddDefaulted_GetRef();
				Entry.State = State;
				Entry.Sequence = Sequence;
			}
		};
		Add(EAnimState::Idle, Clips.Idle);
		Add(EAnimState::Move, Clips.Move);
		Add(EAnimState::Attacking, Clips.Attack);
		Add(EAnimState::BeingHit, Clips.Hit);
		Add(EAnimState::Dying, Clips.Death);
		Add(EAnimState::Appearing, Clips.Appear);
		Add(EAnimState::Falling, Clips.Fall);
	}
	const FString Error = VerifyModel(Parts, Scene.GetWorld()->SpawnActor<AActor>(VisualClass, FTransform::Identity, Spawn));
	if (!Error.IsEmpty()) return Error;
	AttachWeaponNodesToSocket(Visual);
	SyncSourceMuzzleFromScene(Source, Visual);
	Assets.AddUnique(Visual);
	auto& Unit = *Source->UnitData;
	Unit.Modify();
	Unit.Visualize.SoftBindingActorClass = VisualClass;
	Unit.Event.bEnable = true;
	Unit.Event.bGenerateAnimStateChangeEvent = true;
	auto& LOD = Unit.LODShared.RenderLOD;
	for (auto* Band : { &LOD.Data0, &LOD.Data1, &LOD.Data2, &LOD.Data3, &LOD.Data4 })
		Band->Representation = ERepresentationMode::Actor;
	if (Changes)
		for (const TCHAR* Path : { TEXT("Visualize.SoftBindingActorClass"), TEXT("LODShared.RenderLOD"), TEXT("Event.bEnable"), TEXT("Event.bGenerateAnimStateChangeEvent") })
			Changes->Add(Path);
	return FString();
}

FString UMassBattleUnitMCPApi::MCP_UnitUpdateSource(const FString& SourcePath, bool bSaveAssets)
{
	return UpdateSource(AMassBattleUnitSource::Resolve(LoadObject<UBlueprint>(nullptr, *SourcePath)), bSaveAssets);
}

FString UMassBattleUnitMCPApi::UpdateSource(AMassBattleUnitSource* Source, bool bSaveAssets, bool bRebakeVAT, TSet<FString>* Changes, const TArray<UObject*>& Imported)
{
	if (!Source || !Source->UnitData || !Source->GetSourceAsset())
		return MakeErrorJson(TEXT("Update requires a saved source Actor Blueprint with UnitData."));
	if (!Source->HasAnyFlags(RF_ClassDefaultObject))
	{
		AMassBattleUnitSource* Defaults = AMassBattleUnitSource::Resolve(Source->GetSourceAsset());
		UEngine::FCopyPropertiesForUnrelatedObjectsParams CopyOptions;
		CopyOptions.bDoDelta = false;
		UEngine::CopyPropertiesForUnrelatedObjects(Source->UnitData, Defaults->UnitData, CopyOptions);
		Defaults->ExportPath = Source->ExportPath;
		Defaults->VATData = Source->VATData;
		Defaults->VATDriver = Source->VATDriver;
		Defaults->bBakeRenderScale = Source->bBakeRenderScale;
		const FString Result = UpdateSource(Defaults, bSaveAssets, bRebakeVAT, Changes, Imported);
		Source->ExportedUnit = Defaults->ExportedUnit;
		return Result;
	}
	const FString Destination = Source->ExportPath.IsEmpty()
		? GetDefault<UMassBattleUnitSourceSettings>()->ExportRoot / Source->GetSourceAsset()->GetName()
		: Source->ExportPath;
	FText PathError;
	if (!FPackageName::IsValidLongPackageName(Destination, false, &PathError))
		return MakeErrorJson(PathError.ToString());
	const FString Name = FPackageName::GetLongPackageAssetName(Destination);
	const FString ObjectPath = Destination + TEXT(".") + Name;
	UObject* Occupant = LoadObject<UObject>(nullptr, *ObjectPath);
	UMassBattleAgentConfigDataAsset* DestinationUnit = Cast<UMassBattleAgentConfigDataAsset>(Occupant);
	if (Destination.StartsWith(TEXT("/Game/Unit/")) && Destination.EndsWith(TEXT("/Unit"))
		&& (!DestinationUnit || Source->ExportedUnit.Get() != DestinationUnit))
		return MakeErrorJson(TEXT("The registered unit must exist and match the source export before updating."));
	if (Occupant && !DestinationUnit)
		return MakeErrorJson(TEXT("Export destination contains an asset of a different type."));
	UMassBattleAgentConfigDataAsset* TargetUnit = DestinationUnit ? DestinationUnit : Source->ExportedUnit.Get();

	TArray<UObject*> VatAssetsToSave;
	const bool bSceneModel = !Source->SourceModelDigest.IsEmpty() || Source->Model->GetChildActorClass() != nullptr;
	if (bSceneModel && (!Changes || !Imported.IsEmpty() || !TargetUnit))
	{
		const FString ModelError = ExportSceneModel(Source, VatAssetsToSave, Changes);
		if (!ModelError.IsEmpty()) return MakeErrorJson(ModelError);
	}
	const bool bBakeVAT = !bSceneModel && bRebakeVAT && Source->VATData;
	if (bBakeVAT)
	{
		USkeletalMesh* ResolvedSkeletalMesh = Source->VATData->SkeletalMesh.LoadSynchronous();
		{
			FPreviewScene PreviewScene{FPreviewScene::ConstructionValues()};
			FActorSpawnParameters SpawnParameters;
			SpawnParameters.ObjectFlags = RF_Transient;
			SpawnParameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			AActor* Preview = PreviewScene.GetWorld()->SpawnActor<AActor>(Source->GetClass(), FTransform::Identity, SpawnParameters);
			USkeletalMeshComponent* Driver = Preview ? Cast<USkeletalMeshComponent>(Source->VATDriver.GetComponent(Preview)) : nullptr;
			if (Driver && Driver->GetSkeletalMeshAsset())
			{
				ResolvedSkeletalMesh = Driver->GetSkeletalMeshAsset();
			}
		}
		if (!ResolvedSkeletalMesh)
			return MakeErrorJson(TEXT("The selected VAT driver must have a SkeletalMesh."));
		UClass* RendererClass = Source->UnitData->Visualize.RendererClass.LoadSynchronous();
		AMassBattleAgentRenderer* Renderer = RendererClass ? RendererClass->GetDefaultObject<AMassBattleAgentRenderer>() : nullptr;
		UStaticMesh* Mesh = Renderer ? Renderer->AgentMesh.Get() : nullptr;
		if (!Mesh) return MakeErrorJson(TEXT("Source renderer has no StaticMesh for VAT export."));
		UMassBattleATTDataAsset* VatData = Source->VATData;
		VatData->Modify();
		FFoundAnimSequences FoundAnims;
		{
			TArray<TObjectPtr<UAnimSequence>> EnabledSequences;
			for (const FMassBattleATTAnimSequenceInfo& Sequence : VatData->AnimSequences)
				if (Sequence.bEnabled) EnabledSequences.Add(Sequence.AnimSequence);
			auto ResolveBucket = [&](const FAnimData& Bucket)
			{
				TArray<TObjectPtr<UAnimSequence>> Sequences;
				for (int32 Slot = 0; Slot < AnimationHelpers::SlotsPerBucket; ++Slot)
				{
					const int32 Index = static_cast<int32>(AnimationHelpers::GetDataFromIndex(Bucket, Slot).X);
					if (EnabledSequences.IsValidIndex(Index)) Sequences.Add(EnabledSequences[Index]);
				}
				return Sequences;
			};
			const FAnimsData& OldAnims = Source->UnitData->AnimShared.AnimData;
			FoundAnims.Idle = ResolveBucket(OldAnims.IdleAnimData);
			FoundAnims.Move = ResolveBucket(OldAnims.MoveAnimData);
			FoundAnims.Fall = ResolveBucket(OldAnims.FallAnimData);
			FoundAnims.Appear = ResolveBucket(OldAnims.AppearAnimData);
			FoundAnims.Attack = ResolveBucket(OldAnims.AttackAnimData);
			FoundAnims.Hit = ResolveBucket(OldAnims.HitAnimData);
			FoundAnims.Death = ResolveBucket(OldAnims.DeathAnimData);
			FoundAnims.Other = ResolveBucket(OldAnims.OtherAnimData);
		}
		VatData->SkeletalMesh = ResolvedSkeletalMesh;
		VatData->StaticMesh = Mesh;
		if (!UMassBattleATTBakeLibrary::AnimationToTexture(VatData))
			return MakeErrorJson(TEXT("Source VAT bake failed."));
		Source->UnitData->Modify();
		Source->UnitData->AnimShared.AnimData = UMassBattleFuncLibEd::CreateAnimsDataFromSequences(VatData, FoundAnims);
		FString AnimTextureFolder = FPackageName::GetLongPackagePath(Destination);
		FString AnimTextureName = TEXT("AnimDataTex_") + Name;
		if (!Mesh->GetStaticMaterials().IsEmpty() && Mesh->GetStaticMaterials()[0].MaterialInterface)
		{
			UTexture* ExistingTexture = nullptr;
			Mesh->GetStaticMaterials()[0].MaterialInterface->GetTextureParameterValue(FMaterialParameterInfo(TEXT("AnimDataTex")), ExistingTexture);
			if (!ExistingTexture)
				Mesh->GetStaticMaterials()[0].MaterialInterface->GetTextureParameterValue(FMaterialParameterInfo(TEXT("AnimDataTex"), EMaterialParameterAssociation::LayerParameter, 0), ExistingTexture);
			if (ExistingTexture && FPackageName::GetLongPackagePath(ExistingTexture->GetOutermost()->GetName()) == FPackageName::GetLongPackagePath(VatData->GetOutermost()->GetName()))
			{
				AnimTextureFolder = FPackageName::GetLongPackagePath(ExistingTexture->GetOutermost()->GetName());
				AnimTextureName = ExistingTexture->GetName();
			}
		}
		UTexture2D* AnimDataTexture = UMassBattleFuncLibEd::CreateAnimDataTexture(VatData->Animations, AnimTextureFolder, AnimTextureName);
		if (!AnimDataTexture) return MakeErrorJson(TEXT("Source animation frame texture could not be updated."));
		VatAssetsToSave = { VatData, Mesh, AnimDataTexture };
		if (VatData->Mode == EMassBattleATTMode::Vertex)
		{
			VatAssetsToSave.Add(VatData->GetVertexPositionTexture());
			VatAssetsToSave.Add(VatData->GetVertexNormalTexture());
		}
		else
		{
			VatAssetsToSave.Add(VatData->GetBonePositionTexture());
			VatAssetsToSave.Add(VatData->GetBoneRotationTexture());
			VatAssetsToSave.Add(VatData->GetBoneWeightTexture());
		}
		bool bUsesBoneCSMaster = false;
		TArray<TObjectPtr<UMaterialInterface>> MeshSectionMaterials;
		for (const FStaticMaterial& Slot : Mesh->GetStaticMaterials())
		{
			MeshSectionMaterials.Add(Slot.MaterialInterface);
			if (UMaterialInterface* BaseMaterial = Slot.MaterialInterface ? Slot.MaterialInterface->GetBaseMaterial() : nullptr)
			{
				if (BaseMaterial->GetPathName().Contains(TEXT("M_VATMaster_CS")))
				{
					bUsesBoneCSMaster = true;
				}
			}
			if (UMaterialInstanceConstant* Material = Cast<UMaterialInstanceConstant>(Slot.MaterialInterface))
			{
				UMassBattleATTBakeLibrary::UpdateMaterialInstanceFromDataAsset(VatData, Material, EMaterialParameterAssociation::GlobalParameter);
				UMassBattleATTBakeLibrary::UpdateMaterialInstanceFromDataAsset(VatData, Material, EMaterialParameterAssociation::LayerParameter);
				UMaterialEditingLibrary::SetMaterialInstanceStaticSwitchParameterValue(Material, TEXT("LegacyAnimData"), false, EMaterialParameterAssociation::GlobalParameter);
				UMaterialEditingLibrary::SetMaterialInstanceStaticSwitchParameterValue(Material, TEXT("LegacyAnimData"), false, EMaterialParameterAssociation::LayerParameter);
				UTexture* BaseColorTexture = nullptr;
				Material->GetTextureParameterValue(FMaterialParameterInfo(TEXT("BaseColorTex"), EMaterialParameterAssociation::LayerParameter, 0), BaseColorTexture);
				if (BaseColorTexture && BaseColorTexture->GetPathName() != TEXT("/Engine/EngineResources/DefaultTexture.DefaultTexture")
					&& !BaseColorTexture->GetPathName().StartsWith(TEXT("/MassBattle/Core/AgentRenderer/VAT/Tex/Tex_PlaceHolder")))
				{
					Material->SetStaticSwitchParameterValueEditorOnly(FMaterialParameterInfo(TEXT("UseColorTex")), true);
					Material->SetStaticSwitchParameterValueEditorOnly(FMaterialParameterInfo(TEXT("UseColorTex"), EMaterialParameterAssociation::LayerParameter, 0), true);
					Material->UpdateStaticPermutation();
				}
				Material->SetTextureParameterValueEditorOnly(FMaterialParameterInfo(TEXT("AnimDataTex"), EMaterialParameterAssociation::GlobalParameter), AnimDataTexture);
				Material->SetTextureParameterValueEditorOnly(FMaterialParameterInfo(TEXT("AnimDataTex"), EMaterialParameterAssociation::LayerParameter, 0), AnimDataTexture);
				UMaterialEditingLibrary::UpdateMaterialInstance(Material);
				Material->PostEditChange();
				VatAssetsToSave.AddUnique(Material);
			}
		}
		if (bUsesBoneCSMaster && VatData->Mode == EMassBattleATTMode::Bone && Renderer)
		{
			if (UBlueprint* RendererBlueprint = Cast<UBlueprint>(RendererClass->ClassGeneratedBy))
			{
				bool bRendererChanged = false;
				if (Renderer->BoneAnimDataAsset != VatData)
				{
					RendererBlueprint->Modify();
					Renderer->Modify();
					Renderer->BoneAnimDataAsset = VatData;
					bRendererChanged = true;
				}
				if (Renderer->BoneRendererMaterials.IsEmpty())
				{
					RendererBlueprint->Modify();
					Renderer->Modify();
					FMassBattleBoneRendererMaterials Entry;
					Entry.PartIndex = 0;
					Entry.VersionIndex = 0;
					Entry.SectionMaterials = MeshSectionMaterials;
					Entry.BoneStreamIndex = 0;
					Entry.bStaticMaterials = false;
					Renderer->BoneRendererMaterials.Add(MoveTemp(Entry));
					bRendererChanged = true;
				}
				if (bRendererChanged)
				{
					FBlueprintEditorUtils::MarkBlueprintAsModified(RendererBlueprint);
					FKismetEditorUtilities::CompileBlueprint(RendererBlueprint);
					VatAssetsToSave.AddUnique(RendererBlueprint);
				}
			}
		}
	}
	TStrongObjectPtr<UMassBattleAgentConfigDataAsset> BakedUnit;
	UMassBattleAgentConfigDataAsset* ExportData = Source->UnitData;
	bool bScaleChanged = !Changes || bRebakeVAT;
	if (Changes)
	{
		for (const FString& Path : *Changes)
			bScaleChanged |= IsRenderInput(Path) && Source->bBakeRenderScale;
		if (bBakeVAT)
		{
			Changes->Add(TEXT("AnimShared.AnimData"));
			Changes->Add(TEXT("Animating.SampleRate"));
		}
		if (bScaleChanged)
			for (const TCHAR* Field : {TEXT("Scaling.Scale"), TEXT("Visualize.Transform"), TEXT("Visualize.RendererClass"), TEXT("Collider.Radius"), TEXT("Collider.Height")})
				Changes->Add(Field);
	}
	if (!bSceneModel && Source->bBakeRenderScale && (bScaleChanged || !TargetUnit))
	{
		BakedUnit.Reset(DuplicateObject<UMassBattleAgentConfigDataAsset>(ExportData, GetTransientPackage()));
		FString BakeError;
		if (!BakeSourceRenderScale(*BakedUnit.Get(), Destination, Changes, VatAssetsToSave, BakeError))
			return MakeErrorJson(BakeError);
		ExportData = BakedUnit.Get();
	}
	TMap<FString, FString> Before;
	if (TargetUnit)
	{
		TSet<FString> Fields;
		if (Changes) Fields = *Changes;
		else for (TFieldIterator<FProperty> It(TargetUnit->GetClass()); It; ++It)
			if (It->HasAnyPropertyFlags(CPF_Edit) && !It->HasAnyPropertyFlags(CPF_Transient))
				Fields.Add(It->GetName());
		for (const FString& Field : Fields)
		{
			FResolvedPropertyPath From, To;
			if (!ResolvePropertyPath(ExportData, Field, From)
				|| !ResolvePropertyPath(TargetUnit, Field, To))
				return MakeErrorJson(TEXT("Cannot project field ") + Field);
			if (!SameExportValue(From, To))
				Before.Add(Field, ExportProperty(To.Property, To.ValuePtr));
		}
		if (Changes && Changes->IsEmpty() && DestinationUnit && Source->ExportedUnit == DestinationUnit)
		{
			return ToJsonString(NoUnitChange(DestinationUnit));
		}
	}
	if (DestinationUnit)
	{
		Source->Modify();
		Source->ExportedUnit = DestinationUnit;
	}

	FString Error;
	bool bCreated = false;
	bool bMoved = false;
	if (!Source->ExportedUnit)
	{
		Source->Modify();
		Source->ExportedUnit = DuplicateObject<UMassBattleAgentConfigDataAsset>(ExportData, CreatePackage(*Destination), *Name);
		Source->ExportedUnit->SetFlags(RF_Public | RF_Standalone);
		FAssetRegistryModule::AssetCreated(Source->ExportedUnit);
		bCreated = true;
	}
	else if (Source->ExportedUnit->GetOutermost()->GetName() != Destination)
	{
		IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools")).Get();
		if (!AssetTools.RenameAssets({ FAssetRenameData(Source->ExportedUnit,
			FPackageName::GetLongPackagePath(Destination), Name) }))
			return MakeErrorJson(TEXT("Export move failed; source baseline was not advanced."));
		bMoved = true;
	}
	if (!bCreated && !Before.IsEmpty())
	{
		Source->ExportedUnit->Modify();
		for (const auto& Field : Before)
		{
			if (!CopyUnitField(ExportData, TargetUnit, Field.Key))
				return MakeErrorJson(TEXT("Cannot export field ") + Field.Key);
		}
	}
	if (bSceneModel)
	{
		for (const auto& Field : Before)
		{
			FResolvedPropertyPath From, To;
			if (!ResolvePropertyPath(ExportData, Field.Key, From) || !ResolvePropertyPath(Source->ExportedUnit, Field.Key, To)
				|| !SameExportValue(From, To))
				return MakeErrorJson(TEXT("Export differs from BP at ") + Field.Key);
		}
		if (Source->ExportedUnit->Visualize.SoftBindingActorClass != Source->UnitData->Visualize.SoftBindingActorClass)
			return MakeErrorJson(TEXT("The exported unit does not bind the source scene."));
	}
	if (bBakeVAT) Source->ExportedUnit->Animating.SampleRate = FMath::RoundToInt(Source->VATData->SampleRate);
	if (!ApplyHealthBarDefaults(Source->ExportedUnit, bSaveAssets, Error)) return MakeErrorJson(Error);
	if (bSaveAssets)
	{
		for (UObject* Asset : Imported) VatAssetsToSave.AddUnique(Asset);
		for (UObject* Asset : VatAssetsToSave)
			if (Asset && !SaveAsset(Asset, Error)) return MakeErrorJson(Error);
	}
	if (bSaveAssets && (bCreated || bMoved || !Before.IsEmpty() || bRebakeVAT) && !SaveAsset(Source->ExportedUnit, Error)) return MakeErrorJson(Error);
	TArray<TSharedPtr<FJsonValue>> Diff;
	for (const auto& Field : Before)
	{
		FString After;
		if (!TryExportPath(Source->ExportedUnit, Field.Key, After) || After == Field.Value) continue;
		TSharedPtr<FJsonObject> Change = MakeShared<FJsonObject>();
		Change->SetStringField(TEXT("path"), Field.Key);
		Change->SetStringField(TEXT("before"), Field.Value);
		Change->SetStringField(TEXT("after"), After);
		Diff.Add(MakeShared<FJsonValueObject>(Change));
	}
	Source->Modify();
	TSharedPtr<FJsonObject> Result = MakeSuccess();
	Result->SetStringField(TEXT("asset_path"), Source->ExportedUnit->GetPathName());
	Result->SetBoolField(TEXT("saved"), bSaveAssets);
	Result->SetBoolField(TEXT("created"), bCreated);
	Result->SetBoolField(TEXT("moved"), bMoved);
	Result->SetBoolField(TEXT("model_reimported"), !Imported.IsEmpty());
	Result->SetBoolField(TEXT("vat_rebaked"), bBakeVAT);
	Result->SetBoolField(TEXT("render_scale_baked"), !bSceneModel && Source->bBakeRenderScale && bScaleChanged);
	Result->SetArrayField(TEXT("applied_diff"), Diff);
	Source->LastReport = ToJsonString(Result);
	auto* Blueprint = CastChecked<UBlueprint>(Source->GetSourceAsset());
	const FString Report = Source->LastReport;
	FBlueprintEditorUtils::MarkBlueprintAsModified(Blueprint);
	if (bSaveAssets && !SaveAsset(Blueprint, Error)) return MakeErrorJson(Error);
	return Report;
}

FString UMassBattleUnitMCPApi::MCP_UnitList(const FString& OptionsJson)
{
	TSharedPtr<FJsonObject> Options = ParseObject(OptionsJson);
	if (!Options.IsValid())
	{
		return MakeErrorJson(TEXT("OptionsJson is not valid JSON"));
	}

	FString Query;
	Options->TryGetStringField(TEXT("query"), Query);
	Query = Query.ToLower();

	int32 Limit = MaxDefaultUnitList;
	TryGetIntField(Options, TEXT("limit"), Limit);
	Limit = FMath::Clamp(Limit, 1, 2000);

	bool bLoadFields = true;
	Options->TryGetBoolField(TEXT("load_fields"), bLoadFields);

	TArray<TSharedPtr<FJsonValue>> Units;
	const TArray<FAssetData> Assets = ScanUnitAssets(Options);
	for (const FAssetData& Asset : Assets)
	{
		const FString ObjectPath = Asset.GetObjectPathString();
		if (!Query.IsEmpty() && !ObjectPath.ToLower().Contains(Query))
		{
			continue;
		}
		if (Units.Num() >= Limit)
		{
			break;
		}
		Units.Add(MakeShared<FJsonValueObject>(BuildUnitSummary(Asset, bLoadFields, Options)));
	}

	TSharedPtr<FJsonObject> Root = MakeSuccess();
	Root->SetNumberField(TEXT("count"), Units.Num());
	Root->SetNumberField(TEXT("total_scanned"), Assets.Num());
	AddRootsToJson(Root, Options);
	Root->SetObjectField(TEXT("default_ignore_policy"), BuildIgnorePolicyJson());
	Root->SetStringField(TEXT("default_detail"), TEXT("simple"));
	Root->SetArrayField(TEXT("units"), Units);
	return ToJsonString(Root);
}

FString UMassBattleUnitMCPApi::MCP_UnitGet(const FString& UnitPath, const FString& OptionsJson)
{
	TSharedPtr<FJsonObject> Options = ParseObject(OptionsJson);
	if (!Options.IsValid())
	{
		return MakeErrorJson(TEXT("OptionsJson is not valid JSON"));
	}

	FString Error;
	UMassBattleAgentConfigDataAsset* Unit = LoadUnit(UnitPath, Error);
	if (!Unit)
	{
		return MakeErrorJson(Error);
	}

	TSharedPtr<FJsonObject> Root = MakeSuccess();
	AMassBattleUnitSource* Source = Unit->GetTypedOuter<AMassBattleUnitSource>();
	UObject* TargetAsset = Source ? Source->GetSourceAsset() : Unit;
	Root->SetStringField(TEXT("AssetName"), TargetAsset->GetName());
	Root->SetStringField(TEXT("ObjectPath"), TargetAsset->GetPathName());
	Root->SetStringField(TEXT("Class"), TargetAsset->GetClass()->GetPathName());
	if (Source)
	{
		Root->SetStringField(TEXT("export_path"), Source->ExportPath);
		Root->SetStringField(TEXT("exported_unit"), GetObjectPathString(Source->ExportedUnit));
		Root->SetStringField(TEXT("last_report"), Source->LastReport);
		Root->SetStringField(TEXT("model_digest"), Source->SourceModelDigest);
		Root->SetBoolField(TEXT("bake_render_scale"), Source->bBakeRenderScale);
	}
	Root->SetStringField(TEXT("detail"), GetDetailLabel(Options));
	Root->SetObjectField(TEXT("default_ignore_policy"), BuildIgnorePolicyJson());
	Root->SetObjectField(TEXT("Data"), BuildSourceAlignedUnitJson(Unit, Options));
	return ToJsonString(Root);
}

FString UMassBattleUnitMCPApi::MCP_UnitGetSchema(const FString& OptionsJson)
{
	TSharedPtr<FJsonObject> Options = ParseObject(OptionsJson);
	if (!Options.IsValid())
	{
		return MakeErrorJson(TEXT("OptionsJson is not valid JSON"));
	}

	bool bRecursive = true;
	Options->TryGetBoolField(TEXT("recursive"), bRecursive);
	int32 Depth = bRecursive ? 3 : 0;
	TryGetIntField(Options, TEXT("depth"), Depth);
	Depth = FMath::Clamp(Depth, 0, 8);

	TArray<TSharedPtr<FJsonValue>> Fields;
	for (TFieldIterator<FProperty> It(UMassBattleAgentConfigDataAsset::StaticClass()); It; ++It)
	{
		FProperty* Property = *It;
		const FString Name = Property->GetName();
		if (ShouldSkipTopLevelField(Name, Options))
		{
			continue;
		}

		const EFieldRole Role = ClassifyTopLevelField(Name);
		Fields.Add(MakeShared<FJsonValueObject>(BuildFieldSchemaObject(Name, Property, Role)));
		if (FStructProperty* StructProperty = CastField<FStructProperty>(Property))
		{
			AddSchemaFieldsRecursive(Fields, StructProperty->Struct, Name, Role, Depth - 1);
		}
	}

	TSharedPtr<FJsonObject> Root = MakeSuccess();
	Root->SetStringField(TEXT("asset_class"), UMassBattleAgentConfigDataAsset::StaticClass()->GetPathName());
	Root->SetObjectField(TEXT("default_ignore_policy"), BuildIgnorePolicyJson());
	Root->SetArrayField(TEXT("fields"), Fields);
	return ToJsonString(Root);
}

FString UMassBattleUnitMCPApi::MCP_UnitExport(const FString& OptionsJson)
{
	TSharedPtr<FJsonObject> Options = ParseObject(OptionsJson);
	if (!Options.IsValid())
	{
		return MakeErrorJson(TEXT("OptionsJson is not valid JSON"));
	}

	FString Format = TEXT("csv");
	Options->TryGetStringField(TEXT("format"), Format);
	Format = Format.ToLower();

	TArray<FString> Fields = GetExportFields(Options);
	TArray<FAssetData> Assets = ScanUnitAssets(Options);

	TArray<TSharedPtr<FJsonValue>> Rows;
	TArray<FString> CsvLines;
	TArray<FString> Header = { TEXT("AssetName"), TEXT("ObjectPath"), TEXT("PackagePath") };
	Header.Append(Fields);
	TArray<FString> EscapedHeader;
	for (const FString& Column : Header)
	{
		EscapedHeader.Add(EscapeCsv(Column));
	}
	CsvLines.Add(FString::Join(EscapedHeader, TEXT(",")));

	for (const FAssetData& Asset : Assets)
	{
		FString LoadError;
		UObject* Loaded = LoadUnit(Asset.GetObjectPathString(), LoadError);
		TSharedPtr<FJsonObject> Row = BuildUnitSummary(Asset, false, Options);
		TArray<FString> CsvCells = {
			EscapeCsv(Asset.AssetName.ToString()),
			EscapeCsv(Asset.GetObjectPathString()),
			EscapeCsv(Asset.PackagePath.ToString())
		};

		for (const FString& Field : Fields)
		{
			FString Value;
			if (Loaded && TryExportPath(Loaded, Field, Value))
			{
				Row->SetStringField(Field, Value);
			}
			CsvCells.Add(EscapeCsv(Value));
		}
		Rows.Add(MakeShared<FJsonValueObject>(Row));
		CsvLines.Add(FString::Join(CsvCells, TEXT(",")));
	}

	IFileManager::Get().MakeDirectory(*GetExportDir(), true);
	FString OutputPath;
	if (!Options->TryGetStringField(TEXT("output_path"), OutputPath) || OutputPath.IsEmpty())
	{
		OutputPath = FPaths::Combine(GetExportDir(), FString::Printf(TEXT("massbattle_units_%s.%s"), *FDateTime::UtcNow().ToString(TEXT("%Y%m%d_%H%M%S")), Format == TEXT("json") ? TEXT("json") : TEXT("csv")));
	}

	bool bSaved = false;
	if (Format == TEXT("json"))
	{
		TSharedPtr<FJsonObject> ExportRoot = MakeShared<FJsonObject>();
		ExportRoot->SetArrayField(TEXT("fields"), [&Fields]()
		{
			TArray<TSharedPtr<FJsonValue>> Values;
			for (const FString& Field : Fields)
			{
				Values.Add(MakeShared<FJsonValueString>(Field));
			}
			return Values;
		}());
		ExportRoot->SetArrayField(TEXT("rows"), Rows);
		bSaved = FFileHelper::SaveStringToFile(ToJsonString(ExportRoot), *OutputPath);
	}
	else
	{
		bSaved = FFileHelper::SaveStringToFile(FString::Join(CsvLines, LINE_TERMINATOR), *OutputPath);
	}

	if (!bSaved)
	{
		return MakeErrorJson(FString::Printf(TEXT("Failed to save export: %s"), *OutputPath));
	}

	TSharedPtr<FJsonObject> Root = MakeSuccess();
	Root->SetStringField(TEXT("format"), Format);
	Root->SetStringField(TEXT("output_path"), OutputPath);
	Root->SetNumberField(TEXT("unit_count"), Rows.Num());
	Root->SetArrayField(TEXT("fields"), [&Fields]()
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		for (const FString& Field : Fields)
		{
			Values.Add(MakeShared<FJsonValueString>(Field));
		}
		return Values;
	}());
	return ToJsonString(Root);
}

static bool CollectUnitDelta(UObject* Target, UObject* Staged, const TArray<TSharedPtr<FJsonObject>>& Patches,
	TSet<FString>& Changes, TSet<FString>& ExportOnly, TArray<TSharedPtr<FJsonValue>>& AppliedDiffs, FString& Error)
{
	AMassBattleUnitSource* Source = Target->GetTypedOuter<AMassBattleUnitSource>();
	for (const auto& Patch : Patches)
	{
		FPatchPreview Preview;
		if (!ApplyPatch(Staged, Patch, false, Preview)) { Error = Preview.Error; return false; }
		FResolvedPropertyPath From, To;
		if (!ResolvePropertyPath(Staged, Preview.Path, From)
			|| !ResolvePropertyPath(Target, Preview.Path, To))
			{ Error = TEXT("Invalid field ") + Preview.Path; return false; }
		if (From.Property->Identical(From.ValuePtr, To.ValuePtr))
		{
			if (Source && Source->ExportedUnit && !(Source->bBakeRenderScale && IsRenderInput(Preview.Path)))
			{
				FResolvedPropertyPath Output;
				if (ResolvePropertyPath(Source->ExportedUnit, Preview.Path, Output)
					&& !From.Property->Identical(From.ValuePtr, Output.ValuePtr))
				{
					ExportOnly.Add(Preview.Path);
					Preview.Before = ExportProperty(Output.Property, Output.ValuePtr);
					AppliedDiffs.Add(MakeShared<FJsonValueObject>(PatchPreviewToJson(Preview)));
				}
			}
			continue;
		}
		Changes.Add(Preview.Path);
		AppliedDiffs.Add(MakeShared<FJsonValueObject>(PatchPreviewToJson(Preview)));
	}
	return true;
}

static TOptional<double> ReadStaticMeshRenderMinimumZ(const UStaticMesh& Mesh)
{
	const FStaticMeshRenderData* RenderData = Mesh.GetRenderData();
	if (!RenderData) return {};
	TOptional<double> Minimum;
	for (const FStaticMeshLODResources& LOD : RenderData->LODResources)
	{
		const FPositionVertexBuffer& Positions = LOD.VertexBuffers.PositionVertexBuffer;
		if (Positions.GetNumVertices() > 0 && !Positions.GetVertexData()) return {};
		for (uint32 Index = 0; Index < Positions.GetNumVertices(); ++Index)
		{
			const double Z = Positions.VertexPosition(Index).Z;
			Minimum = Minimum.IsSet() ? FMath::Min(Minimum.GetValue(), Z) : Z;
		}
	}
	return Minimum;
}

static FString RebaseStaticUnitMeshToGround(const FString& UnitPath, bool bDryRun, bool bSaveAssets)
{
	FString Error;
	const UMassBattleAgentConfigDataAsset* Unit = LoadUnit(UnitPath, Error);
	if (!Unit) return MakeErrorJson(Error);
	const UClass* RendererClass = Unit->Visualize.RendererClass.LoadSynchronous();
	const AMassBattleAgentRenderer* Renderer = RendererClass ? RendererClass->GetDefaultObject<AMassBattleAgentRenderer>() : nullptr;
	UStaticMesh* Mesh = Renderer ? Renderer->AgentMesh.Get() : nullptr;
	if (!Mesh) return MakeErrorJson(TEXT("The unit has no exported static mesh."));

	FStaticMeshCompilingManager::Get().FinishCompilation({ Mesh });
	TArray<TPair<int32, double>> SourceLODs;
	double MinimumZ = TNumericLimits<double>::Max();
	auto ReadMinimum = [&MinimumZ](const FMeshDescription& Description, double ScaleZ)
	{
		const FStaticMeshConstAttributes Attributes(Description);
		const TVertexAttributesConstRef<FVector3f> Positions = Attributes.GetVertexPositions();
		for (const FVertexID Vertex : Description.Vertices().GetElementIDs())
		{
			MinimumZ = FMath::Min(MinimumZ, Positions[Vertex].Z * ScaleZ);
		}
	};
	for (int32 LOD = 0; LOD < Mesh->GetNumSourceModels(); ++LOD)
	{
		if (const FMeshDescription* Description = Mesh->GetMeshDescription(LOD))
		{
			const double ScaleZ = Mesh->GetSourceModel(LOD).BuildSettings.BuildScale3D.Z;
			if (FMath::IsNearlyZero(ScaleZ)) return MakeErrorJson(TEXT("The mesh has a zero LOD build scale on Z."));
			SourceLODs.Emplace(LOD, ScaleZ);
			ReadMinimum(*Description, ScaleZ);
		}
	}
	FMeshDescription* HiRes = Mesh->GetHiResMeshDescription();
	const double HiResScaleZ = HiRes ? Mesh->GetHiResSourceModel().BuildSettings.BuildScale3D.Z : 1.0;
	if (HiRes)
	{
		if (FMath::IsNearlyZero(HiResScaleZ)) return MakeErrorJson(TEXT("The mesh has a zero high-resolution build scale on Z."));
		ReadMinimum(*HiRes, HiResScaleZ);
	}
	if (SourceLODs.IsEmpty() || MinimumZ == TNumericLimits<double>::Max())
		return MakeErrorJson(TEXT("The exported mesh has no editable source geometry."));

	const double ShiftZ = FMath::Max(0.0, -MinimumZ);
	const TOptional<double> RenderBefore = ReadStaticMeshRenderMinimumZ(*Mesh);
	const TSharedPtr<FJsonObject> Result = MakeSuccess();
	Result->SetStringField(TEXT("mesh"), Mesh->GetPathName());
	Result->SetNumberField(TEXT("source_minimum_z"), MinimumZ);
	Result->SetNumberField(TEXT("geometry_translation_z"), ShiftZ);
	if (RenderBefore.IsSet()) Result->SetNumberField(TEXT("render_minimum_z"), RenderBefore.GetValue());
	Result->SetBoolField(TEXT("dry_run"), bDryRun);
	if (bDryRun) return ToJsonString(Result);

	const bool bRebuild = ShiftZ > 0.0 || (RenderBefore.IsSet() && RenderBefore.GetValue() < -UE_KINDA_SMALL_NUMBER);
	if (bRebuild)
	{
		TArray<FName> Referencers;
		GetAssetRegistry().GetReferencers(Mesh->GetOutermost()->GetFName(), Referencers);
		for (FName Package : Referencers)
		{
			TArray<FAssetData> Assets;
			GetAssetRegistry().GetAssetsByPackageName(Package, Assets);
			if (Assets.ContainsByPredicate([](const FAssetData& Asset)
			{
				return Asset.AssetClassPath == UMassBattleATTDataAsset::StaticClass()->GetClassPathName();
			})) return MakeErrorJson(TEXT("The mesh is bound to VAT data and must be rebaked with that data."));
		}

		UBodySetup* Body = ShiftZ > 0.0 ? Mesh->GetBodySetup() : nullptr;
		if (Body)
		{
			const FKAggregateGeom& Shapes = Body->AggGeom;
			const int32 Supported = Shapes.SphereElems.Num() + Shapes.BoxElems.Num() + Shapes.SphylElems.Num()
				+ Shapes.TaperedCapsuleElems.Num() + Shapes.ConvexElems.Num();
			if (Shapes.GetElementCount() != Supported)
				return MakeErrorJson(TEXT("The mesh uses a collision shape that this pivot edit cannot preserve."));
		}
		Mesh->Modify();
		for (const TPair<int32, double>& LOD : SourceLODs)
		{
			Mesh->ModifyMeshDescription(LOD.Key);
			FStaticMeshOperations::ApplyTransform(*Mesh->GetMeshDescription(LOD.Key), FTransform(FVector(0, 0, ShiftZ / LOD.Value)));
			Mesh->CommitMeshDescription(LOD.Key);
		}
		if (HiRes)
		{
			Mesh->ModifyHiResMeshDescription();
			FStaticMeshOperations::ApplyTransform(*Mesh->GetHiResMeshDescription(), FTransform(FVector(0, 0, ShiftZ / HiResScaleZ)));
			Mesh->CommitHiResMeshDescription();
		}
		const FVector Shift(0, 0, ShiftZ);
		if (ShiftZ > 0.0)
		{
			for (UStaticMeshSocket* Socket : Mesh->Sockets)
			{
				if (!Socket) continue;
				Socket->Modify();
				Socket->RelativeLocation += Shift;
			}
		}
		if (Body)
		{
			Body->Modify();
			auto TranslateShapes = [&Shift](auto& Shapes)
			{
				for (auto& Shape : Shapes)
				{
					FTransform Transform = Shape.GetTransform();
					Transform.AddToTranslation(Shift);
					Shape.SetTransform(Transform);
				}
			};
			TranslateShapes(Body->AggGeom.SphereElems);
			TranslateShapes(Body->AggGeom.BoxElems);
			TranslateShapes(Body->AggGeom.SphylElems);
			TranslateShapes(Body->AggGeom.TaperedCapsuleElems);
			TranslateShapes(Body->AggGeom.ConvexElems);
			Body->InvalidatePhysicsData();
		}
		Mesh->PostEditChange();
		FStaticMeshCompilingManager::Get().FinishCompilation({ Mesh });
		const TOptional<double> RenderAfter = ReadStaticMeshRenderMinimumZ(*Mesh);
		if (!RenderAfter.IsSet()) return MakeErrorJson(TEXT("No readable render vertices after the mesh rebuild."));
		Result->SetNumberField(TEXT("render_minimum_z"), RenderAfter.GetValue());
		if (RenderAfter.GetValue() < -UE_KINDA_SMALL_NUMBER)
			return MakeErrorJson(FString::Printf(TEXT("The rebuilt mesh still contains render vertices below zero (%.6f)."), RenderAfter.GetValue()));
	}
	const bool bWritePackage = bSaveAssets && (bRebuild || Mesh->GetOutermost()->IsDirty());
	if (bWritePackage && !SaveAsset(Mesh, Error))
		return MakeErrorJson(Error);
	Result->SetBoolField(TEXT("saved"), bWritePackage);
	return ToJsonString(Result);
}

FString UMassBattleUnitMCPApi::MCP_UnitMergeUpdate(const FString& UnitPath, const FString& UnitDataJson, bool bSaveAssets)
{
	TSharedPtr<FJsonObject> Request = ParseObject(UnitDataJson);
	const TSharedPtr<FJsonObject>* MeshOptions = nullptr;
	bool bRebaseStaticMesh = false;
	if (Request.IsValid() && Request->TryGetObjectField(TEXT("options"), MeshOptions)
		&& (*MeshOptions)->TryGetBoolField(TEXT("rebase_static_mesh_to_ground"), bRebaseStaticMesh) && bRebaseStaticMesh)
	{
		if (Request->Values.Num() != 1) return MakeErrorJson(TEXT("Send the static mesh pivot edit as its own unit write."));
		bool bDryRun = false;
		(*MeshOptions)->TryGetBoolField(TEXT("dry_run"), bDryRun);
		return RebaseStaticUnitMeshToGround(UnitPath, bDryRun, bSaveAssets);
	}
	auto MergeRoot = Request;
	if (!MergeRoot.IsValid())
	{
		return MakeErrorJson(TEXT("UnitDataJson is not valid JSON"));
	}

	FString Error;
	UMassBattleAgentConfigDataAsset* Unit = LoadUnit(UnitPath, Error);
	if (!Unit)
	{
		return MakeErrorJson(Error);
	}

	auto* Source = Unit->GetTypedOuter<AMassBattleUnitSource>();
	FString Model, Digest;
	bool bBake = false;
	const bool bHasBake = MergeRoot->TryGetBoolField(TEXT("bake_render_scale"), bBake);
	const bool bHasModel = MergeRoot->TryGetStringField(TEXT("source_glb"), Model);
	if (!Source && (bHasModel || bHasBake)) return MakeErrorJson(TEXT("Export requires a source BP."));
	MergeRoot->RemoveField(TEXT("source_glb"));
	MergeRoot->RemoveField(TEXT("bake_render_scale"));
	if (bHasModel)
	{
		if (!FPaths::GetExtension(Model).Equals(TEXT("glb"), ESearchCase::IgnoreCase) || !FPaths::FileExists(Model))
			return MakeErrorJson(TEXT("Missing GLB source file."));
		const auto Hash = FMD5Hash::HashFile(*Model);
		if (!Hash.IsValid()) return MakeErrorJson(TEXT("Cannot read GLB source."));
		Digest = LexToString(Hash);
	}
	TSharedPtr<FJsonObject> Options = ExtractMergeOptions(MergeRoot);
	TArray<TSharedPtr<FJsonValue>> MergeErrors;
	TArray<TSharedPtr<FJsonObject>> Patches = BuildUnionMergePatches(Unit, MergeRoot, Options, MergeErrors);
	FString ExportPath;
	const bool bChangeExportPath = Source && MergeRoot->TryGetStringField(TEXT("export_path"), ExportPath) && Source->ExportPath != ExportPath;
	if (Patches.IsEmpty() && MergeErrors.IsEmpty() && !bChangeExportPath && !Source)
	{
		return MakeErrorJson(TEXT("UnitDataJson does not contain any mergeable unit fields"));
	}

	TArray<TSharedPtr<FJsonValue>> Diff;
	TSet<FString> Changes, ExportOnly;
	TStrongObjectPtr<UObject> Staged(DuplicateObject(Unit, GetTransientPackage()));
	if (!CollectUnitDelta(Unit, Staged.Get(), Patches, Changes, ExportOnly, Diff, Error))
		AddMergeError(MergeErrors, TEXT("Data"), Error);
	const bool bModelChanged = Source && bHasModel && !IsSourceModelCurrent(Source, Digest);
	const bool bBakeChanged = Source && bHasBake && Source->bBakeRenderScale != bBake;
	bool bPropertiesOnly = false, bDryRun = false;
	Options->TryGetBoolField(TEXT("properties_only"), bPropertiesOnly);
	Options->TryGetBoolField(TEXT("dry_run"), bDryRun);
	const bool bUnchanged = (!Source || Source->ExportedUnit) && Diff.IsEmpty() && !bModelChanged && !bBakeChanged && !bChangeExportPath;
	if (!MergeErrors.IsEmpty() || bDryRun || bUnchanged)
	{
		auto Result = MakeSuccess();
		Result->SetBoolField(TEXT("success"), MergeErrors.IsEmpty());
		Result->SetBoolField(TEXT("applicable"), MergeErrors.IsEmpty());
		Result->SetBoolField(TEXT("no_change"), bUnchanged && MergeErrors.IsEmpty());
		Result->SetStringField(TEXT("asset_path"), Source ? GetObjectPathString(Source->ExportedUnit) : Unit->GetPathName());
		Result->SetBoolField(TEXT("saved"), false);
		Result->SetBoolField(TEXT("model_reimported"), false);
		Result->SetBoolField(TEXT("vat_rebaked"), false);
		Result->SetArrayField(TEXT("diff"), Diff);
		Result->SetArrayField(TEXT("applied_diff"), {});
		Result->SetArrayField(TEXT("merge_errors"), MergeErrors);
		if (!MergeErrors.IsEmpty()) Result->SetStringField(TEXT("error"), ToJsonString(MergeErrors[0]->AsObject()));
		return ToJsonString(Result);
	}
	UObject* Target = Unit;
	TArray<UObject*> Imported;
	if (bModelChanged)
	{
		FPreviewScene Scene{FPreviewScene::ConstructionValues()};
		auto* VAT = Source->VATData.Get();
		auto* Blueprint = CastChecked<UBlueprint>(Source->GetSourceAsset());
		const FString Folder = FPackageName::GetLongPackagePath(Source->ExportPath);
		const FString SceneFolder = UnitSceneFolder(Source, Digest);
		const FString ModelName = TEXT("BP_Scene");
		const FString ModelPackage = SceneFolder / ModelName;
		auto* Visual = LoadObject<UBlueprint>(nullptr, *(ModelPackage + TEXT(".") + ModelName), nullptr, LOAD_NoWarn);
		TArray<AActor*> SceneActors;
		const FTransform ModelSpace = ReleaseToUnitSpace();
		{
			UE::Interchange::FScopedSourceData File(Model);
			FImportAssetParameters Params;
			Params.bIsAutomated = true;
			Params.bReplaceExisting = true;
			Params.ImportLevel = Scene.GetWorld()->PersistentLevel;
			// The BP already owns a model directory. Repeating the filename can
			// truncate distinct scene node names to the same UE package name.
			for (auto* Pipeline : UInterchangeProjectSettingsScript::GetPipelineStackFromSourceData(true, File.GetSourceData()))
			{
				if (auto* Assets = Cast<UInterchangeGenericAssetsPipeline>(Pipeline))
				{
					Assets->bSceneNameSubFolder = false;
					Assets->bAssetTypeSubFolders = true;
				}
				Params.OverridePipelines.Add(FSoftObjectPath(Pipeline));
			}
			Params.OnSceneObjectDoneNative.BindLambda([&](UObject* Object)
			{
				if (AActor* Actor = Cast<AActor>(Object)) SceneActors.AddUnique(Actor);
			});
			Params.OnAssetsImportDoneNative.BindLambda([&](const TArray<UObject*>& Assets) { Imported = Assets; });
			if (!UInterchangeManager::GetInterchangeManager().ImportScene(SceneFolder, File.GetSourceData(), Params))
				return MakeErrorJson(TEXT("UE could not import the GLB scene."));

		}
		if (SceneActors.IsEmpty()) return MakeErrorJson(TEXT("Interchange returned no scene actors."));
		USkeletalMesh* ModelMesh = nullptr;
		FBox Bounds(ForceInit);
		for (AActor* Actor : SceneActors)
		{
			Bounds += Actor->GetComponentsBoundingBox(true).TransformBy(ModelSpace);
			for (USkeletalMeshComponent* Component : TInlineComponentArray<USkeletalMeshComponent*>(Actor))
			{
				auto* Asset = Component->GetSkeletalMeshAsset();
				if (!Asset) continue;
				if (!ModelMesh || Asset->GetRefSkeleton().FindBoneIndex(TEXT("Traverse")) != INDEX_NONE)
					ModelMesh = Asset;
				for (UObject* ImportedObject : Imported)
				{
					auto* Clip = Cast<UAnimSequence>(ImportedObject);
					if (Clip && Clip->GetSkeleton() == Asset->GetSkeleton() && Clip->GetName().Contains(TEXT("Idle")))
					{
						Component->SetAnimationMode(EAnimationMode::AnimationSingleNode);
						Component->AnimationData.AnimToPlay = Clip;
						break;
					}
				}
			}
		}
		if (!ModelMesh) return MakeErrorJson(TEXT("The unit scene contains no skinned model."));
		auto& ModelUnit = *CastChecked<UMassBattleAgentConfigDataAsset>(Staged.Get());
		auto* Fragment = FindSingleTurret(ModelUnit);
		auto* Shared = Fragment ? Fragment->GetMutablePtr<FMBSTSingleTurretShared>() : nullptr;
		UClass* RendererClass = ModelUnit.Visualize.RendererClass.LoadSynchronous();
		auto* Mesh = RendererClass ? RendererClass->GetDefaultObject<AMassBattleAgentRenderer>()->AgentMesh.Get() : nullptr;
		if (Shared && (!Mesh || Folder.IsEmpty() || !Mesh->GetPathName().StartsWith(Folder + TEXT("/"))))
			return MakeErrorJson(TEXT("The renderer mesh must belong to the exported unit."));
		if (Shared)
		{
			UE::Interchange::FScopedSourceData SceneSource(Model);
			UE::Interchange::FScopedTranslator Reader(SceneSource.GetSourceData());
			UE::Interchange::FScopedBaseNodeContainer SceneNodes;
			auto* Nodes = SceneNodes.GetBaseNodeContainer();
			if (!Reader.GetTranslator() || !Reader.GetTranslator()->Translate(*Nodes))
				return MakeErrorJson(TEXT("Interchange could not load the model scene."));
			TMap<FString, FTransform> Pose;
			Nodes->IterateNodesOfType<UInterchangeSceneNode>([&](const FString&, UInterchangeSceneNode* Node)
			{
				FTransform Transform;
				if (Node->GetCustomGlobalTransform(Nodes, ModelSpace, Transform))
					Pose.Add(Node->GetDisplayLabel(), Transform);
			});
			const auto* Yaw = Pose.Find(Pose.Contains(TEXT("Traverse")) ? TEXT("Traverse") : TEXT("Turret_Yaw"));
			const auto* Pitch = Pose.Find(Pose.Contains(TEXT("Elevation")) ? TEXT("Elevation") : TEXT("Gun_Pitch"));
			const auto* End = Pose.Find(TEXT("FX_Muzzle"));
			if (!Yaw || !Pitch || !End)
				return MakeErrorJson(FString::Printf(TEXT("Incomplete model attachment nodes (%d scene nodes)."), Pose.Num()));
			const FString Name = Mesh->GetName() + TEXT("_Layout");
			const FString Package = Folder / TEXT("Data") / Name;
			auto* Layout = LoadObject<UMBSTSingleTurretAsset>(nullptr, *(Package + TEXT(".") + Name), nullptr, LOAD_NoWarn);
			if (!Layout)
			{
				Layout = NewObject<UMBSTSingleTurretAsset>(CreatePackage(*Package), FName(*Name), RF_Public | RF_Standalone);
				FAssetRegistryModule::AssetCreated(Layout);
			}
			Layout->Modify();
			Layout->ArticulatedMesh = Mesh;
			Layout->bBodyUsesVAT = VAT != nullptr;
			if (!VAT && !UMBSTSingleTurretEditorLibrary::RefreshRigidGeometry(Layout, ModelMesh, Error))
				return MakeErrorJson(Error);
			const FVector Forward = (End->GetLocation() - Pitch->GetLocation()).GetSafeNormal();
			if (Forward.IsNearlyZero()) return MakeErrorJson(TEXT("Scene attachment direction is undefined."));
			const FTransform EffectSocket(Forward.Rotation(), End->GetLocation());
			Layout->MuzzleTransformObjectSpace = FTransform3f(EffectSocket);
			if (!UMBSTSingleTurretEditorLibrary::AlignLayoutFromSourcePositions(Layout, Yaw->GetLocation(), Pitch->GetLocation(), End->GetLocation(), Error))
				return MakeErrorJson(Error);
			Source->TurretPivot->SetRelativeTransform(*Yaw);
			Source->BarrelPivot->SetRelativeTransform(Pitch->GetRelativeTransform(*Yaw));
			Source->Muzzle->SetRelativeTransform(EffectSocket.GetRelativeTransform(*Pitch));
			Shared->Layout = Layout;
			Changes.Add(TEXT("ExtraData.MutableSharedFragments"));
			Imported.Add(Layout);
			Imported.Add(Mesh);
		}
		if (!Visual)
		{
			Visual = FKismetEditorUtilities::CreateBlueprint(AMassBattleSceneModel::StaticClass(), CreatePackage(*ModelPackage),
				FName(*ModelName), BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
			if (!Visual) return MakeErrorJson(TEXT("Cannot create the scene blueprint."));
			FAssetRegistryModule::AssetCreated(Visual);
		}
		{
			Visual->Modify();
			auto* Script = Visual->SimpleConstructionScript.Get();
			const TArray<USCS_Node*> PreviousNodes = Script->GetAllNodes();
			for (int32 Index = PreviousNodes.Num() - 1; Index >= 0; --Index)
				Script->RemoveNode(PreviousNodes[Index], false);
			auto* Root = Script->CreateNode(USceneComponent::StaticClass(), TEXT("ModelSpace"));
			Root->SetParent(GetDefault<AMassBattleSceneModel>()->GetRootComponent());
			Script->AddNode(Root);
			CastChecked<USceneComponent>(Root->ComponentTemplate)->SetRelativeTransform(ModelSpace);
			// Harvest at the imported origin. HarvestBlueprintFromActors recenters the selection.
			TArray<UActorComponent*> Components;
			for (AActor* Actor : SceneActors)
				for (USceneComponent* Component : TInlineComponentArray<USceneComponent*>(Actor))
					if (!Component->IsVisualizationComponent()) Components.Add(Component);
			FKismetEditorUtilities::FAddComponentsToBlueprintParams Harvest;
			Harvest.OptionalNewRootNode = Root;
			Harvest.HarvestMode = FKismetEditorUtilities::EAddComponentToBPHarvestMode::Havest_AppendOwnerName;
			FKismetEditorUtilities::AddComponentsToBlueprint(Visual, Components, Harvest);
			FKismetEditorUtilities::CompileBlueprint(Visual);
		}
		if (!Visual || !Visual->GeneratedClass || Visual->Status == BS_Error)
			return MakeErrorJson(TEXT("UE could not create the model blueprint from the imported scene."));
		TArray<UMeshComponent*> ImportedParts;
		for (AActor* Actor : SceneActors)
			ImportedParts.Append(ModelGeometry(Actor));
		FActorSpawnParameters Preview;
		Preview.ObjectFlags = RF_Transient;
		Preview.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		const FString SceneError = VerifyModel(ImportedParts, Scene.GetWorld()->SpawnActor<AActor>(
			Visual->GeneratedClass, FTransform::Identity, Preview), ModelSpace);
		if (!SceneError.IsEmpty()) return MakeErrorJson(SceneError);
		Imported.AddUnique(Visual);
		Source->Modify();
		Source->Body->SetStaticMesh(nullptr);
		Source->Turret->SetStaticMesh(nullptr);
		Source->Barrel->SetStaticMesh(nullptr);
		Source->Model->SetRelativeTransform(FTransform::Identity);
		Source->Model->SetChildActorClass(Visual->GeneratedClass.Get());
		ModelUnit.Visualize.Transform.SetRotation(FQuat4f::Identity);
		Changes.Add(TEXT("Visualize.Transform"));
		ModelUnit.Visualize.SoftBindingActorClass = Visual->GeneratedClass.Get();
		Changes.Add(TEXT("Visualize.SoftBindingActorClass"));
		// The source and Mass both instantiate the same scene class.
		auto* SCS = Blueprint->SimpleConstructionScript.Get();
		const TArray<USCS_Node*> Nodes = SCS->GetAllNodes();
		for (auto* Node : Nodes)
			if (Node->ComponentTemplate->IsA<UMeshComponent>())
				SCS->RemoveNodeAndPromoteChildren(Node);
		Source->VATDriver = FComponentReference();
		FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
		Source = AMassBattleUnitSource::Resolve(Blueprint);
		if (!Source || !Source->UnitData) return MakeErrorJson(TEXT("Cannot resolve the imported source BP."));
		Target = Source->UnitData;
		if (Bounds.IsValid)
		{
			const FVector Size = Bounds.GetSize() * FVector(ModelUnit.Visualize.Transform.GetScale3D()) * ModelUnit.Scaling.Scale;
			if (!Changes.Contains(TEXT("Collider.Radius"))) ModelUnit.Collider.Radius = Size.Y * 0.5;
			if (!Changes.Contains(TEXT("Collider.Height"))) ModelUnit.Collider.Height = Size.Z;
			Changes.Add(TEXT("Collider.Radius"));
			Changes.Add(TEXT("Collider.Height"));
		}
	}
	const bool PreviousBake = Source && Source->bBakeRenderScale;
	const FString PreviousDestination = Source ? Source->ExportPath : FString();
	TStrongObjectPtr<UObject> PreviousData(Source && (!Changes.IsEmpty() || bModelChanged)
		? DuplicateObject(Target, GetTransientPackage()) : nullptr);
	if (!Changes.IsEmpty())
	{
		Target->Modify();
		for (const FString& Path : Changes)
		{
			if (!CopyUnitField(Staged.Get(), Target, Path)) return MakeErrorJson(Path);
		}
	}
	if (Source)
	{
		Changes.Append(ExportOnly);
		if (bBakeChanged)
		{
			Source->Modify();
			Source->bBakeRenderScale = bBake;
			for (const TCHAR* Field : {TEXT("Scaling.Scale"), TEXT("Visualize.Transform"), TEXT("Visualize.RendererClass"), TEXT("Collider.Radius"), TEXT("Collider.Height")})
				Changes.Add(Field);
		}
		const bool bMove = bChangeExportPath;
		if (bMove)
		{
			Source->Modify();
			Source->ExportPath = ExportPath;
		}
		const FString PreviousDigest = Source->SourceModelDigest;
		if (bModelChanged)
		{
			Source->Modify();
			Source->SourceModelDigest = Digest;
		}
		const FString Result = UpdateSource(Source, bSaveAssets, bModelChanged, bMove ? nullptr : &Changes, Imported);
		if (!ParseObject(Result)->GetBoolField(TEXT("success")))
		{
			Source->SourceModelDigest = PreviousDigest;
			Source->bBakeRenderScale = PreviousBake;
			Source->ExportPath = PreviousDestination;
			if (PreviousData.IsValid())
				for (const FString& Path : Changes) CopyUnitField(PreviousData.Get(), Target, Path);
		}
		return Result;
	}
	if (!bPropertiesOnly)
	{
		if (!ApplyHealthBarDefaults(Unit, bSaveAssets, Error)) return MakeErrorJson(Error);
	}
	if (!Changes.IsEmpty() && bSaveAssets && !SaveAsset(Target, Error))
	{
		return MakeErrorJson(Error);
	}

	TSharedPtr<FJsonObject> Audit = MakeShared<FJsonObject>();
	Audit->SetStringField(TEXT("timestamp_utc"), FDateTime::UtcNow().ToIso8601());
	Audit->SetStringField(TEXT("type"), TEXT("unit_write"));
	Audit->SetStringField(TEXT("asset_path"), Target->GetPathName());
	Audit->SetArrayField(TEXT("diff"), Diff);
	if (!Changes.IsEmpty()) AppendAuditRecord(Audit);

	TSharedPtr<FJsonObject> Root = MakeSuccess();
	Root->SetStringField(TEXT("asset_path"), Target->GetPathName());
	Root->SetBoolField(TEXT("saved"), bSaveAssets && !Changes.IsEmpty());
	Root->SetArrayField(TEXT("applied_diff"), Diff);
	return ToJsonString(Root);
}

FString UMassBattleUnitMCPApi::MCP_UnitCreate(const FString& CreateSpecJson, bool bSaveAssets)
{
	TSharedPtr<FJsonObject> Spec = ParseObject(CreateSpecJson);
	if (!Spec.IsValid())
	{
		return MakeErrorJson(TEXT("CreateSpecJson is not valid JSON"));
	}
	FString AssetType;
	if (Spec->TryGetStringField(TEXT("asset_type"), AssetType) && AssetType == TEXT("source_actor"))
	{
		FString Name, Path, ObjectPath, Error;
		if (!ResolveCreateTarget(Spec, Name, Path, ObjectPath, Error)) return MakeErrorJson(Error);
		if (!FPackageName::IsValidLongPackageName(Path / Name) || LoadObject<UObject>(nullptr, *ObjectPath))
			return MakeErrorJson(TEXT("Invalid or occupied source asset path."));
		FString TemplatePath;
		UMassBattleAgentConfigDataAsset* Template = nullptr;
		if (Spec->TryGetStringField(TEXT("template_unit"), TemplatePath))
		{
			Template = LoadUnit(TemplatePath, Error);
			if (!Template) return MakeErrorJson(Error);
		}
		bool bBindExisting = false;
		Spec->TryGetBoolField(TEXT("bind_existing_unit"), bBindExisting);
		if (bBindExisting && (!Template || Template->GetTypedOuter<AMassBattleUnitSource>()))
			return MakeErrorJson(TEXT("Binding requires an existing runtime unit."));
		FString VatPath;
		UMassBattleATTDataAsset* VatData = nullptr;
		if (Spec->TryGetStringField(TEXT("vat_data_asset"), VatPath))
		{
			VatData = LoadObject<UMassBattleATTDataAsset>(nullptr, *NormalizeObjectPath(VatPath));
			if (!VatData) return MakeErrorJson(TEXT("vat_data_asset must resolve to a VAT data asset."));
		}
		UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(AMassBattleUnitSource::StaticClass(),
			CreatePackage(*(Path / Name)), *Name, BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
		if (!Blueprint) return MakeErrorJson(TEXT("Could not create source Actor Blueprint."));
		if (VatData)
		{
			USCS_Node* DriverNode = Blueprint->SimpleConstructionScript->CreateNode(USkeletalMeshComponent::StaticClass(), TEXT("SourceModel"));
			CastChecked<USkeletalMeshComponent>(DriverNode->ComponentTemplate)->SetSkeletalMesh(VatData->GetSkeletalMesh());
			Blueprint->SimpleConstructionScript->AddNode(DriverNode);
			FKismetEditorUtilities::CompileBlueprint(Blueprint);
		}
		FAssetRegistryModule::AssetCreated(Blueprint);
		AMassBattleUnitSource* Source = AMassBattleUnitSource::Resolve(Blueprint);
		if (VatData)
		{
			Source->VATData = VatData;
			Source->VATDriver.ComponentProperty = TEXT("SourceModel");
		}
		if (Template)
		{
			UEngine::FCopyPropertiesForUnrelatedObjectsParams CopyOptions;
			CopyOptions.bDoDelta = false;
			UEngine::CopyPropertiesForUnrelatedObjects(Template, Source->UnitData, CopyOptions);
		}
		Spec->TryGetStringField(TEXT("export_path"), Source->ExportPath);
		if (bBindExisting)
		{
			Source->ExportedUnit = Template;
			Source->ExportPath = Template->GetOutermost()->GetName();
		}
		const TSharedPtr<FJsonObject>* InitialData = nullptr;
		if (Spec->TryGetObjectField(TEXT("unit_data"), InitialData))
		{
			const FString Result = MCP_UnitMergeUpdate(ObjectPath, ToJsonString(*InitialData), false);
			if (!ParseObject(Result)->GetBoolField(TEXT("success"))) return Result;
		}
		FBlueprintEditorUtils::MarkBlueprintAsModified(Blueprint);
		if (bSaveAssets && !SaveAsset(Blueprint, Error)) return MakeErrorJson(Error);
		return MCP_UnitGet(ObjectPath, TEXT("{}"));
	}

	FString TemplatePath;
	Spec->TryGetStringField(TEXT("template_unit"), TemplatePath);
	Spec->TryGetStringField(TEXT("source_unit"), TemplatePath);
	if (TemplatePath.IsEmpty())
	{
		FString TemplateError;
		TemplatePath = ResolveDefaultUnitTemplatePath(TemplateError);
		if (TemplatePath.IsEmpty())
		{
			return MakeErrorJson(TemplateError);
		}
	}

	FString AssetName;
	FString PackagePath;
	FString UnitPath;
	FString Error;
	if (!ResolveCreateTarget(Spec, AssetName, PackagePath, UnitPath, Error))
	{
		return MakeErrorJson(Error);
	}

	if (LoadObject<UObject>(nullptr, *UnitPath))
	{
		return MakeErrorJson(FString::Printf(TEXT("Target unit already exists: %s"), *UnitPath));
	}

	UObject* NewUnit = DuplicateAsset(TemplatePath, AssetName, PackagePath, Error);
	if (!NewUnit)
	{
		return MakeErrorJson(Error);
	}

	TArray<TSharedPtr<FJsonValue>> AppliedDiffs;
	TArray<TSharedPtr<FJsonValue>> MergeErrors;
	const TSharedPtr<FJsonObject>* InitialData = nullptr;
	if (Spec->TryGetObjectField(TEXT("unit_data"), InitialData) || Spec->TryGetObjectField(TEXT("initial_unit_data"), InitialData))
	{
		TSharedPtr<FJsonObject> Options = ExtractMergeOptions(*InitialData);
		TArray<TSharedPtr<FJsonObject>> Patches = BuildUnionMergePatches(Cast<UMassBattleAgentConfigDataAsset>(NewUnit), *InitialData, Options, MergeErrors);
		if (!MergeErrors.IsEmpty())
		{
			TSharedPtr<FJsonObject> Root = MakeShared<FJsonObject>();
			Root->SetBoolField(TEXT("success"), false);
			Root->SetStringField(TEXT("error"), TEXT("Create-time unit data contains non-mergeable fields"));
			Root->SetArrayField(TEXT("merge_errors"), MergeErrors);
			return ToJsonString(Root);
		}

		for (const TSharedPtr<FJsonObject>& Patch : Patches)
		{
			FPatchPreview Preview;
			if (!ApplyPatch(NewUnit, Patch, false, Preview))
			{
				return MakeErrorJson(Preview.Error);
			}
			AppliedDiffs.Add(MakeShared<FJsonValueObject>(PatchPreviewToJson(Preview)));
		}
	}

	// A cloned template is structural input, not balance authority. Apply the
	// project engagement policy after initial data so mobility and attack settings
	// are final, while every explicitly authored engagement field keeps precedence.
	// | 克隆模板只提供结构，不拥有数值。先合并初始数据，再按最终移动/攻击状态补齐交战默认值；
	//   所有显式提供的 Trace / Attack / Chase 字段始终优先。
	UMassBattleAgentConfigDataAsset* Unit = Cast<UMassBattleAgentConfigDataAsset>(NewUnit);
	if (!Unit)
	{
		return MakeErrorJson(TEXT("Created asset is not a UMassBattleAgentConfigDataAsset"));
	}

	const TSharedPtr<FJsonObject> ExplicitRoot = InitialData && InitialData->IsValid()
		? *InitialData
		: MakeShared<FJsonObject>();
	const TSharedPtr<FJsonObject>* ExplicitDataField = nullptr;
	const TSharedPtr<FJsonObject> ExplicitData = ExplicitRoot->TryGetObjectField(TEXT("Data"), ExplicitDataField)
		&& ExplicitDataField && ExplicitDataField->IsValid()
		? *ExplicitDataField
		: ExplicitRoot;
	const TSharedPtr<FJsonObject>* ExplicitTraceField = nullptr;
	const TSharedPtr<FJsonObject> ExplicitTrace = ExplicitData->TryGetObjectField(TEXT("Trace"), ExplicitTraceField)
		&& ExplicitTraceField && ExplicitTraceField->IsValid()
		? *ExplicitTraceField
		: nullptr;
	const TSharedPtr<FJsonObject>* ExplicitAttackField = nullptr;
	const TSharedPtr<FJsonObject> ExplicitAttack = ExplicitData->TryGetObjectField(TEXT("Attack"), ExplicitAttackField)
		&& ExplicitAttackField && ExplicitAttackField->IsValid()
		? *ExplicitAttackField
		: nullptr;
	const TSharedPtr<FJsonObject>* ExplicitChaseField = nullptr;
	const TSharedPtr<FJsonObject> ExplicitChase = ExplicitData->TryGetObjectField(TEXT("Chase"), ExplicitChaseField)
		&& ExplicitChaseField && ExplicitChaseField->IsValid()
		? *ExplicitChaseField
		: nullptr;
	const TSharedPtr<FJsonObject>* ExplicitSectorField = nullptr;
	const TSharedPtr<FJsonObject> ExplicitSector = ExplicitTrace.IsValid()
		&& ExplicitTrace->TryGetObjectField(TEXT("SectorTrace"), ExplicitSectorField)
		&& ExplicitSectorField && ExplicitSectorField->IsValid()
		? *ExplicitSectorField
		: nullptr;

	const bool bMoving = Unit->Move.bEnable;
	const bool bArmed = Unit->Attack.bEnable && Unit->Attack.Range > 0.0f;
	const bool bArmedStationary = !bMoving && bArmed;
	constexpr double ChaseAcceptanceRangeRatio = 0.85;
	constexpr double HitToleranceRangeRatio = 1.15;
	constexpr double TracePerceptionRangeRatio = 1.30;
	const double DefaultTraceRadius = bArmed
		? Unit->Attack.Range * TracePerceptionRangeRatio
		: (bMoving ? 1024.0 : 0.0);
	bool bHasExplicitTraceRadius = false;
	TSharedPtr<FJsonObject> SectorPatch = MakeShared<FJsonObject>();
	for (const TCHAR* StateName : { TEXT("Common"), TEXT("Sleep"), TEXT("Patrol"), TEXT("Chase"), TEXT("Reinforce") })
	{
		const TSharedPtr<FJsonObject>* ExplicitStateField = nullptr;
		const TSharedPtr<FJsonObject> ExplicitState = ExplicitSector.IsValid()
			&& ExplicitSector->TryGetObjectField(StateName, ExplicitStateField)
			&& ExplicitStateField && ExplicitStateField->IsValid()
			? *ExplicitStateField
			: nullptr;
		const bool bExplicitRadius = ExplicitState.IsValid() && ExplicitState->HasField(TEXT("TraceRadius"));
		bHasExplicitTraceRadius |= bExplicitRadius;
		if (!bExplicitRadius)
		{
			TSharedPtr<FJsonObject> StatePatch = MakeShared<FJsonObject>();
			StatePatch->SetNumberField(TEXT("TraceRadius"), DefaultTraceRadius);
			SectorPatch->SetObjectField(StateName, StatePatch);
		}
	}

	TSharedPtr<FJsonObject> TracePatch = MakeShared<FJsonObject>();
	TracePatch->SetObjectField(TEXT("SectorTrace"), SectorPatch);
	if (!bMoving && (!ExplicitTrace.IsValid() || !ExplicitTrace->HasField(TEXT("bEnable"))) && !bHasExplicitTraceRadius)
	{
		TracePatch->SetBoolField(TEXT("bEnable"), bArmedStationary);
	}
	TSharedPtr<FJsonObject> EngagementDataPatch = MakeShared<FJsonObject>();
	EngagementDataPatch->SetObjectField(TEXT("Trace"), TracePatch);
	if (bArmed && (!ExplicitAttack.IsValid() || !ExplicitAttack->HasField(TEXT("RangeToleranceHit"))))
	{
		TSharedPtr<FJsonObject> AttackPatch = MakeShared<FJsonObject>();
		AttackPatch->SetNumberField(TEXT("RangeToleranceHit"), Unit->Attack.Range * HitToleranceRangeRatio);
		EngagementDataPatch->SetObjectField(TEXT("Attack"), AttackPatch);
	}
	if (bArmed && (!ExplicitChase.IsValid() || !ExplicitChase->HasField(TEXT("AcceptanceRadius"))))
	{
		TSharedPtr<FJsonObject> ChasePatch = MakeShared<FJsonObject>();
		ChasePatch->SetNumberField(TEXT("AcceptanceRadius"), Unit->Attack.Range * ChaseAcceptanceRangeRatio);
		EngagementDataPatch->SetObjectField(TEXT("Chase"), ChasePatch);
	}
	TSharedPtr<FJsonObject> EngagementPolicyPatch = MakeShared<FJsonObject>();
	EngagementPolicyPatch->SetObjectField(TEXT("Data"), EngagementDataPatch);

	TSharedPtr<FJsonObject> EngagementPolicyOptions = MakeShared<FJsonObject>();
	TArray<TSharedPtr<FJsonObject>> EngagementPolicyPatches = BuildUnionMergePatches(Unit, EngagementPolicyPatch, EngagementPolicyOptions, MergeErrors);
	if (!MergeErrors.IsEmpty())
	{
		TSharedPtr<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetBoolField(TEXT("success"), false);
		Root->SetStringField(TEXT("error"), TEXT("MCP engagement default policy contains non-mergeable fields"));
		Root->SetArrayField(TEXT("merge_errors"), MergeErrors);
		return ToJsonString(Root);
	}
	for (const TSharedPtr<FJsonObject>& Patch : EngagementPolicyPatches)
	{
		FPatchPreview Preview;
		if (!ApplyPatch(NewUnit, Patch, false, Preview))
		{
			return MakeErrorJson(Preview.Error);
		}
		AppliedDiffs.Add(MakeShared<FJsonValueObject>(PatchPreviewToJson(Preview)));
	}

	// Project presentation defaults share the existing style profile and merge path.
	// | 表现默认值复用风格配置和现有写入入口，不改变攻击、伤害或移动逻辑。
	const auto JsonObject = [](const TSharedPtr<FJsonObject>& Parent, const TCHAR* Key)
	{
		const TSharedPtr<FJsonObject>* Child = nullptr;
		return Parent.IsValid() && Parent->TryGetObjectField(Key, Child) && Child && Child->IsValid()
			? *Child : MakeShared<FJsonObject>();
	};
	const TSharedPtr<FJsonObject> FxPolicy = JsonObject(LoadUnitStyleConfig(Spec), TEXT("combat_fx_defaults"));
	TSharedPtr<FJsonObject> FxDefaultReport = MakeShared<FJsonObject>();
	if (!FxPolicy->Values.IsEmpty())
	{
		const TSharedPtr<FJsonObject> FxSpec = JsonObject(Spec, TEXT("combat_fx"));
		// DoAll shares its final patch for FX precedence; gameplay arrays keep their merge policy.
		// | DoAll 传最终补丁确定 FX 优先级；玩法数组仍遵守原合并选项。
		const TSharedPtr<FJsonObject> ContextRoot = Spec->HasField(TEXT("combat_fx_context"))
			? JsonObject(Spec, TEXT("combat_fx_context")) : ExplicitData;
		const TSharedPtr<FJsonObject> ContextData = ContextRoot->HasField(TEXT("Data"))
			? JsonObject(ContextRoot, TEXT("Data")) : ContextRoot;
		const TSharedPtr<FJsonObject> ContextAttack = JsonObject(ContextData, TEXT("Attack"));
		const TSharedPtr<FJsonObject> ContextHit = JsonObject(ContextData, TEXT("Hit"));
		FString Family;
		Spec->TryGetStringField(TEXT("family"), Family);
		const FString Label = PackagePath + TEXT("/") + AssetName + TEXT("/") + Family;
		const auto Classify = [&](const TCHAR* RulesKey, const TCHAR* DefaultKey, const TCHAR* OverrideKey)
		{
			FString Value;
			if (FxSpec->TryGetStringField(OverrideKey, Value)) return Value;
			FxPolicy->TryGetStringField(DefaultKey, Value);
			const TArray<TSharedPtr<FJsonValue>>* Rules = nullptr;
			if (FxPolicy->TryGetArrayField(RulesKey, Rules))
			{
				for (const TSharedPtr<FJsonValue>& RuleValue : *Rules)
				{
					const TSharedPtr<FJsonObject> Rule = RuleValue->AsObject();
					for (const FString& Token : ReadStringArrayField(Rule, TEXT("contains_any")))
					{
						if (Label.Contains(Token)) return Rule->GetStringField(TEXT("value"));
					}
				}
			}
			return Value;
		};
		FString Weapon = Classify(TEXT("weapon_rules"), TEXT("default_weapon"), TEXT("weapon_category"));
		const FString Surface = Classify(TEXT("surface_rules"), TEXT("default_surface"), TEXT("impact_surface"));
		bool bAttackEnabled = Unit->Attack.bEnable;
		ContextAttack->TryGetBoolField(TEXT("bEnable"), bAttackEnabled);
		if (!bAttackEnabled) Weapon = TEXT("unarmed");
		const TSharedPtr<FJsonObject> WeaponProfiles = JsonObject(FxPolicy, TEXT("weapon_profiles"));
		const TSharedPtr<FJsonObject> HitProfiles = JsonObject(FxPolicy, TEXT("hit_profiles"));
		if (!WeaponProfiles->HasField(Weapon) || !HitProfiles->HasField(Surface))
		{
			return MakeErrorJson(TEXT("combat_fx requires a known weapon_category and impact_surface from the style profile"));
		}
		const TArray<TSharedPtr<FJsonValue>>* ContextProjectiles = nullptr;
		const bool bContextHasProjectiles = ContextAttack->TryGetArrayField(TEXT("SpawnProjectile"), ContextProjectiles);
		bool bProjectileAttack = !Unit->Attack.SpawnProjectile.IsEmpty();
		if (Spec->HasField(TEXT("combat_fx_context")) && bContextHasProjectiles)
		{
			// Direct UnitCreate has already merged data; DoAll's pending union cannot clear an array.
			// | 普通 UnitCreate 已合并数据；DoAll 待执行的 union 空数组不会清除模板弹丸。
			const TSharedPtr<FJsonObject> ContextOptions = ExtractMergeOptions(ContextRoot);
			bool bReplaceContextArrays = false;
			ContextOptions->TryGetBoolField(TEXT("replace_arrays"), bReplaceContextArrays);
			ContextOptions->TryGetBoolField(TEXT("replace_array_values"), bReplaceContextArrays);
			bProjectileAttack = !ContextProjectiles->IsEmpty() || (!bReplaceContextArrays && bProjectileAttack);
		}
		TSharedPtr<FJsonObject> FxData = MakeShared<FJsonObject>();
		if (!ContextAttack->HasField(TEXT("SpawnFx")))
		{
			const TArray<TSharedPtr<FJsonValue>> Templates = bProjectileAttack ? TArray<TSharedPtr<FJsonValue>>()
				: JsonObject(WeaponProfiles, *Weapon)->GetArrayField(TEXT("attack_fx"));
			const TSharedPtr<FJsonObject> Offset = JsonObject(FxSpec, TEXT("muzzle_offset"));
			TArray<const FFxConfig_Attack*> MuzzleAnchors;
			if (Offset->Values.IsEmpty())
			{
				for (const FFxConfig_Attack& Existing : Unit->Attack.SpawnFx)
				{
					if (!Existing.bEnable || Existing.SpawnOrigin != ESpawnOrigin::AtSelf) continue;
					const bool bDuplicateAnchor = MuzzleAnchors.ContainsByPredicate([&Existing](const FFxConfig_Attack* Anchor)
					{
						return Anchor->Transform.GetTranslation() == Existing.Transform.GetTranslation()
							&& Anchor->Transform.GetRotation() == Existing.Transform.GetRotation()
							&& Anchor->Delay == Existing.Delay
							&& Anchor->BindToAnimIndex == Existing.BindToAnimIndex;
					});
					if (!bDuplicateAnchor) MuzzleAnchors.Add(&Existing);
				}
			}
			TArray<TSharedPtr<FJsonValue>> Entries;
			// Each authored hand/animation/time receives one copy of the selected style.
			// Flash, tracer and smoke at the same anchor must not multiply that style.
			for (int32 AnchorIndex = 0; AnchorIndex < FMath::Max(1, MuzzleAnchors.Num()); ++AnchorIndex)
			{
				for (const TSharedPtr<FJsonValue>& Template : Templates)
				{
					TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
					FJsonObject::Duplicate(Template->AsObject(), Entry);
					const TSharedPtr<FJsonObject> Transform = JsonObject(Entry, TEXT("Transform"));
					if (MuzzleAnchors.IsValidIndex(AnchorIndex))
					{
						const FFxConfig_Attack& Anchor = *MuzzleAnchors[AnchorIndex];
						const FVector3f Point = Anchor.Transform.GetTranslation();
						const FQuat4f Rotation = Anchor.Transform.GetRotation();
						TSharedPtr<FJsonObject> TranslationJson = MakeShared<FJsonObject>();
						TranslationJson->SetNumberField(TEXT("X"), Point.X);
						TranslationJson->SetNumberField(TEXT("Y"), Point.Y);
						TranslationJson->SetNumberField(TEXT("Z"), Point.Z);
						TSharedPtr<FJsonObject> RotationJson = MakeShared<FJsonObject>();
						RotationJson->SetNumberField(TEXT("X"), Rotation.X);
						RotationJson->SetNumberField(TEXT("Y"), Rotation.Y);
						RotationJson->SetNumberField(TEXT("Z"), Rotation.Z);
						RotationJson->SetNumberField(TEXT("W"), Rotation.W);
						Transform->SetObjectField(TEXT("Translation"), TranslationJson);
						Transform->SetObjectField(TEXT("Rotation"), RotationJson);
						Entry->SetNumberField(TEXT("Delay"), Anchor.Delay);
						Entry->SetNumberField(TEXT("BindToAnimIndex"), Anchor.BindToAnimIndex);
					}
					else if (!Offset->Values.IsEmpty())
					{
						Transform->SetObjectField(TEXT("Translation"), Offset);
					}
					Entry->SetObjectField(TEXT("Transform"), Transform);
					Entries.Add(MakeShared<FJsonValueObject>(Entry));
				}
			}
			TSharedPtr<FJsonObject> FxAttack = MakeShared<FJsonObject>();
			FxAttack->SetArrayField(TEXT("SpawnFx"), Entries);
			FxData->SetObjectField(TEXT("Attack"), FxAttack);
		}
		else
		{
			TSharedPtr<FJsonObject> FxAttack = MakeShared<FJsonObject>();
			FxAttack->SetField(TEXT("SpawnFx"), ContextAttack->TryGetField(TEXT("SpawnFx")));
			FxData->SetObjectField(TEXT("Attack"), FxAttack);
		}
		if (!ContextHit->HasField(TEXT("SpawnFx")))
		{
			TSharedPtr<FJsonObject> FxHit = MakeShared<FJsonObject>();
			FxHit->SetArrayField(TEXT("SpawnFx"), HitProfiles->GetArrayField(Surface));
			FxData->SetObjectField(TEXT("Hit"), FxHit);
		}
		else
		{
			TSharedPtr<FJsonObject> FxHit = MakeShared<FJsonObject>();
			FxHit->SetField(TEXT("SpawnFx"), ContextHit->TryGetField(TEXT("SpawnFx")));
			FxData->SetObjectField(TEXT("Hit"), FxHit);
		}
		if (bProjectileAttack && !ContextAttack->HasField(TEXT("SpawnProjectile")))
		{
			const TSharedPtr<FJsonObject> Variants = JsonObject(FxPolicy, TEXT("projectile_visual_variants"));
			FStructProperty* AttackProperty = FindFProperty<FStructProperty>(Unit->GetClass(), TEXT("Attack"));
			const TSharedPtr<FJsonObject> AttackJson = PropertyToJsonValue(AttackProperty, &Unit->Attack, 8)->AsObject();
			TArray<TSharedPtr<FJsonValue>> Projectiles = AttackJson->GetArrayField(TEXT("SpawnProjectile"));
			bool bRemapped = false;
			for (const TSharedPtr<FJsonValue>& Value : Projectiles)
			{
				const TSharedPtr<FJsonObject> Projectile = Value->AsObject();
				FString SourcePath, VariantPath;
				if (Projectile->TryGetStringField(TEXT("ProjectileConfigDataAsset"), SourcePath)
					&& Variants->TryGetStringField(SourcePath, VariantPath))
				{
					Projectile->SetStringField(TEXT("ProjectileConfigDataAsset"), VariantPath);
					bRemapped = true;
				}
			}
			if (bRemapped)
			{
				const TSharedPtr<FJsonObject> FxAttack = JsonObject(FxData, TEXT("Attack"));
				FxAttack->SetArrayField(TEXT("SpawnProjectile"), Projectiles);
				FxData->SetObjectField(TEXT("Attack"), FxAttack);
			}
		}
		// UnitHere consumes the embedded shared fragment, not the referenced profile.
		// Preserve explicit authoring; remap only inherited visual projectile defaults.
		if (!JsonObject(ContextData, TEXT("ExtraData"))->HasField(TEXT("MutableSharedFragments")))
		{
			const TSharedPtr<FJsonObject> Variants = JsonObject(FxPolicy, TEXT("projectile_visual_variants"));
			for (FInstancedStruct& Fragment : Unit->ExtraData.MutableSharedFragments)
			{
				if (!Fragment.IsValid() || Fragment.GetScriptStruct()->GetPathName()
					!= TEXT("/Script/MassBattleSingleTurretRuntime.MBSTMobileFireShared")) continue;
				FObjectPropertyBase* ProjectileProperty = FindFProperty<FObjectPropertyBase>(
					Fragment.GetScriptStruct(), TEXT("ProjectileConfig"));
				if (!ProjectileProperty) continue;
				void* ValuePtr = ProjectileProperty->ContainerPtrToValuePtr<void>(Fragment.GetMutableMemory());
				UObject* Source = ProjectileProperty->GetObjectPropertyValue(ValuePtr);
				FString VariantPath;
				if (Source && Variants->TryGetStringField(Source->GetPathName(), VariantPath))
				{
					UObject* Variant = StaticLoadObject(ProjectileProperty->PropertyClass, nullptr, *VariantPath);
					if (!Variant) return MakeErrorJson(TEXT("Combat FX embedded projectile default could not be loaded"));
					ProjectileProperty->SetObjectPropertyValue(ValuePtr, Variant);
				}
			}
		}
		TSharedPtr<FJsonObject> FxPatch = MakeShared<FJsonObject>();
		FxPatch->SetObjectField(TEXT("Data"), FxData);
		TSharedPtr<FJsonObject> FxOptions = MakeShared<FJsonObject>();
		FxOptions->SetBoolField(TEXT("replace_arrays"), true);
		const TArray<TSharedPtr<FJsonObject>> FxPatches = BuildUnionMergePatches(Unit, FxPatch, FxOptions, MergeErrors);
		if (!MergeErrors.IsEmpty()) return MakeErrorJson(TEXT("Combat FX style defaults contain non-mergeable fields"));
		for (const TSharedPtr<FJsonObject>& Patch : FxPatches)
		{
			FPatchPreview Preview;
			if (!ApplyPatch(NewUnit, Patch, false, Preview)) return MakeErrorJson(Preview.Error);
			AppliedDiffs.Add(MakeShared<FJsonValueObject>(PatchPreviewToJson(Preview)));
		}
		FxDefaultReport->SetStringField(TEXT("weapon_category"), Weapon);
		FxDefaultReport->SetStringField(TEXT("impact_surface"), Surface);
		FxDefaultReport->SetBoolField(TEXT("launch_owned_by_projectile"), bProjectileAttack);
		FxDefaultReport->SetBoolField(TEXT("explicit_attack_fx_preserved"), ContextAttack->HasField(TEXT("SpawnFx")));
		FxDefaultReport->SetBoolField(TEXT("explicit_hit_fx_preserved"), ContextHit->HasField(TEXT("SpawnFx")));
	}

	if (!ApplyHealthBarDefaults(Unit, bSaveAssets, Error)) return MakeErrorJson(Error);
	if (bSaveAssets && !SaveAsset(NewUnit, Error))
	{
		return MakeErrorJson(Error);
	}

	TSharedPtr<FJsonObject> Audit = MakeShared<FJsonObject>();
	Audit->SetStringField(TEXT("timestamp_utc"), FDateTime::UtcNow().ToIso8601());
	Audit->SetStringField(TEXT("type"), TEXT("create_unit"));
	Audit->SetStringField(TEXT("template_path"), TemplatePath);
	Audit->SetStringField(TEXT("asset_path"), NewUnit->GetPathName());
	Audit->SetArrayField(TEXT("diff"), AppliedDiffs);
	AppendAuditRecord(Audit);

	TSharedPtr<FJsonObject> Root = MakeSuccess();
	Root->SetStringField(TEXT("operation"), TEXT("create_unit"));
	Root->SetStringField(TEXT("template_path"), TemplatePath);
	Root->SetStringField(TEXT("asset_path"), NewUnit->GetPathName());
	Root->SetBoolField(TEXT("created"), true);
	Root->SetBoolField(TEXT("saved"), bSaveAssets);
	Root->SetArrayField(TEXT("applied_diff"), AppliedDiffs);
	Root->SetObjectField(TEXT("combat_fx_defaults"), FxDefaultReport);
	return ToJsonString(Root);
}

FString UMassBattleUnitMCPApi::MCP_UnitDeleteSoft(const FString& UnitPath, const FString& OptionsJson)
{
	if (AMassBattleUnitSource::Resolve(FSoftObjectPath(NormalizeObjectPath(UnitPath)).TryLoad()))
	{
		TSharedPtr<FJsonObject> Options = ParseObject(OptionsJson);
		if (!Options.IsValid()) return MakeErrorJson(TEXT("OptionsJson is not valid JSON"));
		Options->SetStringField(TEXT("mode"), TEXT("soft"));
		Options->SetStringField(TEXT("delete_mode"), TEXT("soft"));
		return MCP_UnitDelete(UnitPath, ToJsonString(Options));
	}
	TSharedPtr<FJsonObject> Options = ParseObject(OptionsJson);
	if (!Options.IsValid())
	{
		return MakeErrorJson(TEXT("OptionsJson is not valid JSON"));
	}

	bool bDryRun = true;
	Options->TryGetBoolField(TEXT("dry_run"), bDryRun);

	FString Error;
	UMassBattleAgentConfigDataAsset* Unit = LoadUnit(UnitPath, Error);
	if (!Unit)
	{
		return MakeErrorJson(Error);
	}

	IAssetRegistry& Registry = GetAssetRegistry();
	TArray<FName> Referencers;
	Registry.GetReferencers(Unit->GetOutermost()->GetFName(), Referencers);

	TArray<TSharedPtr<FJsonValue>> RefJson;
	for (const FName& Referencer : Referencers)
	{
		RefJson.Add(MakeShared<FJsonValueString>(Referencer.ToString()));
	}

	FString TrashRoot = TEXT("/Game/_Trash/MassBattle/Units");
	Options->TryGetStringField(TEXT("trash_root"), TrashRoot);
	const FString DateFolder = FDateTime::UtcNow().ToString(TEXT("%Y-%m-%d"));
	const FString NewPackagePath = TrashRoot / DateFolder;
	const FString NewName = Unit->GetName();

	bool bMoved = false;
	if (!bDryRun)
	{
		IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools")).Get();
		TArray<FAssetRenameData> RenameData;
		RenameData.Emplace(Unit, NewPackagePath, NewName);
		bMoved = AssetTools.RenameAssets(RenameData);
		if (!bMoved)
		{
			return MakeErrorJson(FString::Printf(TEXT("Failed to move %s to %s/%s"), *UnitPath, *NewPackagePath, *NewName));
		}
	}

	TSharedPtr<FJsonObject> Root = MakeSuccess();
	Root->SetBoolField(TEXT("dry_run"), bDryRun);
	Root->SetBoolField(TEXT("moved"), bMoved);
	Root->SetStringField(TEXT("source_path"), UnitPath);
	Root->SetStringField(TEXT("trash_path"), NewPackagePath / NewName + TEXT(".") + NewName);
	Root->SetArrayField(TEXT("referencers"), RefJson);
	Root->SetStringField(TEXT("safety_note"), TEXT("This is a soft delete by move. Permanent deletion and reference replacement are intentionally not part of this tool."));
	return ToJsonString(Root);
}

FString UMassBattleUnitMCPApi::MCP_UnitDelete(const FString& UnitPath, const FString& OptionsJson)
{
	TSharedPtr<FJsonObject> Options = ParseObject(OptionsJson);
	if (!Options.IsValid())
	{
		return MakeErrorJson(TEXT("OptionsJson is not valid JSON"));
	}

	FString Error;
	UMassBattleAgentConfigDataAsset* Unit = LoadUnit(UnitPath, Error);
	if (!Unit)
	{
		return MakeErrorJson(Error);
	}

	const FString DeleteMode = NormalizeDeleteMode(Options);
	bool bDeleteExported = false;
	Options->TryGetBoolField(TEXT("delete_exported_unit"), bDeleteExported);
	AMassBattleUnitSource* Source = Unit->GetTypedOuter<AMassBattleUnitSource>();
	UObject* DeleteTarget = Source ? Source->GetSourceAsset() : Unit;
	TArray<TSharedPtr<FJsonValue>> Referencers = BuildReferencerJson(DeleteTarget, Source && bDeleteExported ? Source->ExportedUnit.Get() : nullptr);
	if (Source && bDeleteExported) Referencers.Append(BuildReferencerJson(Source->ExportedUnit, DeleteTarget));

	bool bAllowReferenced = DeleteMode == TEXT("soft");
	Options->TryGetBoolField(TEXT("allow_referenced"), bAllowReferenced);
	bool bForce = false;
	Options->TryGetBoolField(TEXT("force"), bForce);

	FString TrashRoot = TEXT("/Game/_Trash/MassBattle/Units");
	Options->TryGetStringField(TEXT("trash_root"), TrashRoot);
	const FString DateFolder = FDateTime::UtcNow().ToString(TEXT("%Y-%m-%d"));
	const FString TrashPackagePath = TrashRoot / DateFolder;
	const FString TrashAssetName = DeleteTarget->GetName();
	const FString TrashPath = TrashPackagePath / TrashAssetName + TEXT(".") + TrashAssetName;

	const bool bHasReferencers = !Referencers.IsEmpty();
	const bool bApplicable = DeleteMode == TEXT("soft") || !bHasReferencers || bAllowReferenced;

	auto DeleteRequest = MakeSuccess();
	DeleteRequest->SetStringField(TEXT("target_path"), UnitPath);
	DeleteRequest->SetStringField(TEXT("delete_mode"), DeleteMode);
	DeleteRequest->SetBoolField(TEXT("delete_exported_unit"), bDeleteExported);
	DeleteRequest->SetArrayField(TEXT("referencers"), Referencers);
	DeleteRequest->SetBoolField(TEXT("allow_referenced"), bAllowReferenced);
	DeleteRequest->SetBoolField(TEXT("force"), bForce);
	DeleteRequest->SetBoolField(TEXT("applicable"), bApplicable);
	DeleteRequest->SetStringField(TEXT("safety_note"), TEXT("Soft delete moves the asset to trash. Hard delete permanently deletes the asset and is blocked by referencers unless allow_referenced=true."));
	if (DeleteMode == TEXT("soft"))
	{
		DeleteRequest->SetStringField(TEXT("trash_package_path"), TrashPackagePath);
		DeleteRequest->SetStringField(TEXT("trash_asset_name"), TrashAssetName);
		DeleteRequest->SetStringField(TEXT("trash_path"), TrashPath);
	}
	if (!bApplicable)
	{
		DeleteRequest->SetStringField(TEXT("blocked_reason"), TEXT("Hard delete has referencers and allow_referenced=false"));
	}

	bool bDryRun = true;
	Options->TryGetBoolField(TEXT("dry_run"), bDryRun);
	if (bDryRun || !bApplicable)
	{
		DeleteRequest->SetBoolField(TEXT("dry_run"), bDryRun);
		DeleteRequest->SetBoolField(TEXT("would_delete"), bApplicable);
		return ToJsonString(DeleteRequest);
	}
	TSharedPtr<FJsonObject> Result;
	if (!DeleteUnitAssets(DeleteRequest, Result, Error)) return MakeErrorJson(Error);
	return ToJsonString(Result);
}

FString UMassBattleUnitMCPApi::MCP_UnitFindAssets(const FString& QueryJson)
{
	TSharedPtr<FJsonObject> Query = ParseObject(QueryJson);
	if (!Query.IsValid())
	{
		return MakeErrorJson(TEXT("QueryJson is not valid JSON"));
	}

	FString Text;
	Query->TryGetStringField(TEXT("query"), Text);
	Text = Text.ToLower();

	int32 Limit = 100;
	TryGetIntField(Query, TEXT("limit"), Limit);
	Limit = FMath::Clamp(Limit, 1, 1000);

	TArray<FName> Roots = ParseRoots(Query);
	TArray<FString> RootStrings;
	for (const FName& Root : Roots)
	{
		RootStrings.Add(Root.ToString());
	}

	IAssetRegistry& Registry = GetAssetRegistry();
	Registry.ScanPathsSynchronous(RootStrings, true);

	FARFilter Filter;
	Filter.bRecursivePaths = true;
	Filter.PackagePaths = Roots;
	AddObjectClassFilter(Filter, UMassBattleAgentConfigDataAsset::StaticClass());
	AddObjectClassFilter(Filter, UStaticMesh::StaticClass());
	AddObjectClassFilter(Filter, USkeletalMesh::StaticClass());
	AddObjectClassFilter(Filter, UNiagaraSystem::StaticClass());
	AddObjectClassFilter(Filter, UMassBattleATTDataAsset::StaticClass());
	Filter.ClassPaths.Add(FTopLevelAssetPath(TEXT("/Script/AnimToTexture"), TEXT("AnimToTextureDataAsset")));
	AddObjectClassFilter(Filter, UBlueprint::StaticClass());
	Filter.bRecursiveClasses = true;

	TArray<FAssetData> Assets;
	Registry.GetAssets(Filter, Assets);
	Assets.Sort([](const FAssetData& A, const FAssetData& B)
	{
		return A.GetObjectPathString() < B.GetObjectPathString();
	});

	TArray<TSharedPtr<FJsonValue>> Results;
	for (const FAssetData& Asset : Assets)
	{
		const FString ObjectPath = Asset.GetObjectPathString();
		if (!Text.IsEmpty() && !ObjectPath.ToLower().Contains(Text))
		{
			continue;
		}
		if (Results.Num() >= Limit)
		{
			break;
		}

		TSharedPtr<FJsonObject> Item = MakeShared<FJsonObject>();
		Item->SetStringField(TEXT("name"), Asset.AssetName.ToString());
		Item->SetStringField(TEXT("path"), ObjectPath);
		Item->SetStringField(TEXT("class"), Asset.AssetClassPath.ToString());
		Item->SetStringField(TEXT("package_path"), Asset.PackagePath.ToString());
		Item->SetStringField(TEXT("style_family"), InferStyleFamily(ObjectPath));
		Results.Add(MakeShared<FJsonValueObject>(Item));
	}

	TSharedPtr<FJsonObject> Root = MakeSuccess();
	Root->SetNumberField(TEXT("count"), Results.Num());
	AddRootsToJson(Root, Query);
	Root->SetArrayField(TEXT("assets"), Results);
	return ToJsonString(Root);
}

FString UMassBattleUnitMCPApi::MCP_UnitGetApiStatus()
{
	TSharedPtr<FJsonObject> Root = MakeSuccess();
	Root->SetStringField(TEXT("api_name"), TEXT("MassBattleUnitMCPApi"));
	Root->SetStringField(TEXT("module"), TEXT("MassBattleEditorMCP"));
	Root->SetStringField(TEXT("dependency_note"), TEXT("Independent from UMGMCP. Any MCP transport can call these JSON UFUNCTION endpoints."));

	auto Tool = [](const FString& Name, const FString& Category, const FString& Description)
	{
		TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetStringField(TEXT("name"), Name);
		Obj->SetStringField(TEXT("category"), Category);
		Obj->SetStringField(TEXT("description"), Description);
		return MakeShared<FJsonValueObject>(Obj);
	};

	TArray<TSharedPtr<FJsonValue>> Tools;
	Tools.Add(Tool(TEXT("MCP_UnitList"), TEXT("unit.query"), TEXT("List MassBattle unit config assets.")));
	Tools.Add(Tool(TEXT("MCP_UnitGet"), TEXT("unit.query"), TEXT("Get one unit with default ignore policy.")));
	Tools.Add(Tool(TEXT("MCP_UnitGetSchema"), TEXT("unit.schema"), TEXT("Expose editable schema and field roles.")));
	Tools.Add(Tool(TEXT("MCP_UnitExport"), TEXT("unit.export"), TEXT("Export balance fields to CSV/JSON.")));
	Tools.Add(Tool(TEXT("MCP_UnitCreate"), TEXT("unit.create"), TEXT("Create a unit from the default or specified template, then optionally apply initial unit data.")));
	Tools.Add(Tool(TEXT("MCP_UnitUpdateSource"), TEXT("unit.write"), TEXT("Run the source blueprint Export / Update action.")));
	Tools.Add(Tool(TEXT("MCP_UnitMergeUpdate"), TEXT("unit.write"), TEXT("Union-write partial source-aligned JSON to an existing unit and optionally save.")));
	Tools.Add(Tool(TEXT("MCP_UnitDeleteSoft"), TEXT("unit.lifecycle"), TEXT("Move a unit to trash after referencer scan.")));
	Tools.Add(Tool(TEXT("MCP_UnitDelete"), TEXT("unit.delete"), TEXT("Delete a unit explicitly; dry_run=true by default.")));
	Tools.Add(Tool(TEXT("MCP_UnitFindAssets"), TEXT("unit.assets"), TEXT("Find existing assets for unit generation.")));
	Tools.Add(Tool(TEXT("MCP_StyleSummarizeUnits"), TEXT("style.query"), TEXT("Summarize style organization.")));
	Tools.Add(Tool(TEXT("MCP_StylePlanOrganizeUnits"), TEXT("style.organize"), TEXT("Plan style-based folder organization.")));
	Tools.Add(Tool(TEXT("MCP_EditorListProfiles"), TEXT("unit_editor.profile"), TEXT("List style profiles and authoring recipes.")));
	Tools.Add(Tool(TEXT("MCP_EditorGetProfile"), TEXT("unit_editor.profile"), TEXT("Read one style profile or authoring recipe.")));
	Tools.Add(Tool(TEXT("MCP_EditorPlanUnitAuthoringWorkflow"), TEXT("unit_editor.workflow"), TEXT("Plan a staged workflow across prepare, animation update, VAT create/refresh, and organization.")));
	Tools.Add(Tool(TEXT("MCP_EditorApplyUnitAuthoringWorkflow"), TEXT("unit_editor.workflow"), TEXT("Apply a reviewed staged unit authoring workflow; dry_run=true by default.")));
	Tools.Add(Tool(TEXT("MCP_EditorPlanPreparePurchasedAsset"), TEXT("unit_editor.prepare"), TEXT("Plan discovery, official naming, and optional source-folder organization for a purchased skeletal asset pack.")));
	Tools.Add(Tool(TEXT("MCP_EditorApplyPreparePurchasedAsset"), TEXT("unit_editor.prepare"), TEXT("Apply a reviewed purchased-asset preparation plan; dry_run=true by default.")));
	Tools.Add(Tool(TEXT("MCP_EditorDiscoverCompatibleAnimations"), TEXT("unit_editor.animation"), TEXT("Discover compatible animation sequences across explicit and style-configured search roots.")));
	Tools.Add(Tool(TEXT("MCP_EditorPlanAddAnimationsToUnit"), TEXT("unit_editor.animation"), TEXT("Use MassBattleEditor functions to plan an AnimShared update for an existing unit.")));
	Tools.Add(Tool(TEXT("MCP_EditorValidateAddAnimationsToUnit"), TEXT("unit_editor.animation"), TEXT("Validate whether an animation-set edit can produce an applicable unit merge plan.")));
	Tools.Add(Tool(TEXT("MCP_EditorApplyAddAnimationsToUnit"), TEXT("unit_editor.animation"), TEXT("Plan and apply an AnimShared update for an existing unit.")));
	Tools.Add(Tool(TEXT("MCP_EditorPlanCreateVatUnit"), TEXT("unit_editor.create.diagnostic"), TEXT("Diagnostic: preview the MassBattleTools DoAll-equivalent VAT unit plan. Strict apply still requires canonical complete inputs.")));
	Tools.Add(Tool(TEXT("MCP_EditorValidateCreateVatUnit"), TEXT("unit_editor.create.diagnostic"), TEXT("Diagnostic: validate DoAll-equivalent VAT unit inputs without writing assets.")));
	Tools.Add(Tool(TEXT("MCP_EditorApplyCreateVatUnit"), TEXT("unit_editor.create"), TEXT("Primary non-selection DoAll-equivalent VAT unit authoring entry. Requires canonical complete inputs and validates before writing assets.")));
	Tools.Add(Tool(TEXT("MCP_EditorPlanCreateVatUnitFromSelection"), TEXT("unit_editor.create.diagnostic"), TEXT("Diagnostic: infer the DoAll spec from current selection or selected_assets and return it for review.")));
	Tools.Add(Tool(TEXT("MCP_EditorApplyCreateVatUnitFromSelection"), TEXT("unit_editor.create"), TEXT("Primary one-click current selection -> generate entry matching the MassBattleTools DoAll workflow.")));
	Tools.Add(Tool(TEXT("MCP_EditorInspectActorAssembly"), TEXT("unit_editor.actor"), TEXT("Inspect an Actor's modular skeletal/static component assembly and weapon bindings.")));
	Tools.Add(Tool(TEXT("MCP_EditorInspectVatAnimation"), TEXT("unit_editor.actor"), TEXT("Audit assembled skin weights, baked VAT position-frame motion, lookup UVs, and the selected animation profile.")));
	Tools.Add(Tool(TEXT("MCP_EditorPlanCreateVatUnitFromActor"), TEXT("unit_editor.actor"), TEXT("Plan Actor assembly followed by strict VAT unit authoring.")));
	Tools.Add(Tool(TEXT("MCP_EditorApplyCreateVatUnitFromActor"), TEXT("unit_editor.actor"), TEXT("Assemble an Actor and weapon into an animation-compatible SkeletalMesh, then author the VAT unit.")));
	Tools.Add(Tool(TEXT("MCP_EditorPlanOrganizeUnitAssets"), TEXT("unit_editor.organize"), TEXT("Plan moving a unit and its editor-generated linked assets into the selected style layout.")));
	Tools.Add(Tool(TEXT("MCP_EditorApplyOrganizeUnitAssets"), TEXT("unit_editor.organize"), TEXT("Apply a reviewed linked-asset organization plan; dry_run=true by default.")));
	Root->SetArrayField(TEXT("tools"), Tools);
	Root->SetObjectField(TEXT("default_ignore_policy"), BuildIgnorePolicyJson());
	return ToJsonString(Root);
}

FString UMassBattleStyleMCPApi::MCP_StyleSummarizeUnits(const FString& OptionsJson)
{
	TSharedPtr<FJsonObject> Options = ParseObject(OptionsJson);
	if (!Options.IsValid())
	{
		return MakeErrorJson(TEXT("OptionsJson is not valid JSON"));
	}

	TMap<FString, int32> FamilyCounts;
	TMap<FString, int32> CategoryCounts;
	TMap<FString, int32> StyleIndexCounts;
	int32 UnitCount = 0;

	for (const FAssetData& Asset : ScanUnitAssets(Options))
	{
		UnitCount++;
		const FString ObjectPath = Asset.GetObjectPathString();
		FamilyCounts.FindOrAdd(InferStyleFamily(ObjectPath))++;
		CategoryCounts.FindOrAdd(InferPathCategory(ObjectPath))++;

		FString StyleIndex = TEXT("unknown");
		if (UObject* Loaded = Asset.GetAsset())
		{
			TryExportPath(Loaded, TEXT("StyleType.Index"), StyleIndex);
		}
		StyleIndexCounts.FindOrAdd(StyleIndex)++;
	}

	auto MapToObject = [](const TMap<FString, int32>& Map)
	{
		TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
		for (const TPair<FString, int32>& Pair : Map)
		{
			Obj->SetNumberField(Pair.Key, Pair.Value);
		}
		return Obj;
	};

	TSharedPtr<FJsonObject> Root = MakeSuccess();
	AddRootsToJson(Root, Options);
	Root->SetNumberField(TEXT("unit_count"), UnitCount);
	Root->SetObjectField(TEXT("style_families"), MapToObject(FamilyCounts));
	Root->SetObjectField(TEXT("path_categories"), MapToObject(CategoryCounts));
	Root->SetObjectField(TEXT("style_indices"), MapToObject(StyleIndexCounts));
	return ToJsonString(Root);
}

FString UMassBattleStyleMCPApi::MCP_StylePlanOrganizeUnits(const FString& OptionsJson)
{
	TSharedPtr<FJsonObject> Options = ParseObject(OptionsJson);
	if (!Options.IsValid())
	{
		return MakeErrorJson(TEXT("OptionsJson is not valid JSON"));
	}

	FString TargetRoot = TEXT("/Game/MassBattle/Units");
	Options->TryGetStringField(TEXT("target_root"), TargetRoot);

	TArray<TSharedPtr<FJsonValue>> Moves;
	for (const FAssetData& Asset : ScanUnitAssets(Options))
	{
		const FString ObjectPath = Asset.GetObjectPathString();
		const FString Family = InferStyleFamily(ObjectPath);
		FString StyleIndex = TEXT("0");
		if (UObject* Loaded = Asset.GetAsset())
		{
			TryExportPath(Loaded, TEXT("StyleType.Index"), StyleIndex);
		}

		const FString DestinationPackagePath = TargetRoot / Family / (TEXT("Style") + StyleIndex);
		TSharedPtr<FJsonObject> Move = MakeShared<FJsonObject>();
		Move->SetStringField(TEXT("source_path"), ObjectPath);
		Move->SetStringField(TEXT("asset_name"), Asset.AssetName.ToString());
		Move->SetStringField(TEXT("style_family"), Family);
		Move->SetStringField(TEXT("style_index"), StyleIndex);
		Move->SetStringField(TEXT("destination_package_path"), DestinationPackagePath);
		Move->SetStringField(TEXT("destination_path"), DestinationPackagePath / Asset.AssetName.ToString() + TEXT(".") + Asset.AssetName.ToString());
		Moves.Add(MakeShared<FJsonValueObject>(Move));
	}

	TSharedPtr<FJsonObject> Root = MakeSuccess();
	Root->SetStringField(TEXT("plan_type"), TEXT("style_organize_units"));
	Root->SetStringField(TEXT("target_root"), TargetRoot);
	Root->SetBoolField(TEXT("dry_run_only"), true);
	Root->SetStringField(TEXT("note"), TEXT("This style MCP currently produces a reviewable move plan only; use AssetTools-based move support after confirming folder conventions."));
	Root->SetArrayField(TEXT("moves"), Moves);
	return ToJsonString(Root);
}

bool UMassBattleUnitMCPApi::ApplyHealthBarDefaults(UMassBattleAgentConfigDataAsset* Unit, bool bSaveAssets, FString& Error)
{
#if ENGINE_MAJOR_VERSION > 5 || ENGINE_MINOR_VERSION >= 8
    const FString PolicyPath = FPaths::ProjectDir() / TEXT("MassBattleDataEditor/health_bar_policy.json");
    if (!FPaths::FileExists(PolicyPath)) return true;
    UClass* RendererClass = Unit ? Unit->Visualize.RendererClass.LoadSynchronous() : nullptr;
    if (!RendererClass) return true;
    AMassBattleAgentRenderer* Renderer = RendererClass->GetDefaultObject<AMassBattleAgentRenderer>();
    UMassBattleMCPBridge* Bridge = GEditor ? GEditor->GetEditorSubsystem<UMassBattleMCPBridge>() : nullptr;
    if (!Bridge)
    {
        Error = TEXT("MassBattleMCPBridge editor subsystem is unavailable.");
        return false;
    }
    FString PolicyText;
    if (!FFileHelper::LoadFileToString(PolicyText, *PolicyPath))
    {
        Error = TEXT("The shared health bar policy could not be read.");
        return false;
    }
    const TSharedPtr<FJsonObject> Policy = ParseObject(PolicyText);
    const double CellSize = Policy->GetObjectField(TEXT("bar"))->GetNumberField(TEXT("thickness_uu"));
    const int32 Cells = FMath::CeilToInt(FMath::Loge(static_cast<double>(Unit->Health.Maximum) + 1.0));
    const FVector2D Size(Cells * CellSize, 3.0 * CellSize);
    auto Command = [&](const FString& Name, const TSharedPtr<FJsonObject>& Params)
    {
        TSharedPtr<FJsonObject> Result = ParseObject(Bridge->ExecuteCommand(Name, Params));
        if (!Result.IsValid() || !Result->GetBoolField(TEXT("success")))
        {
            Error = Result.IsValid() ? ToJsonString(Result) : TEXT("The shared health bar operation returned no result.");
            return TSharedPtr<FJsonObject>();
        }
        return Result;
    };
    UNiagaraSystem* Source = Renderer->NiagaraSystemAsset;
    if (Source && Source->GetName().Contains(TEXT("NS_Assembly")))
    {
        // Composite multi-part Niagara systems have per-part emitters (P0..Pn); never replace with single-emitter NS_RTS_AgentTemplate.
        return true;
    }
    auto HasRtsHealthEmitter = [](const UNiagaraSystem* Candidate) -> bool
    {
        if (!Candidate) return false;
        for (const FNiagaraEmitterHandle& Handle : Candidate->GetEmitterHandles())
        {
            if (Handle.GetName() == TEXT("HealthBarRenderer_RTS"))
            {
                return true;
            }
        }
        return false;
    };
    const bool bGeneric = !Source || !HasRtsHealthEmitter(Source)
        || Source->GetPathName().StartsWith(TEXT("/MassBattle/Core/AgentRenderer/NS_AgentRenderer_Template."))
        || Source->GetName().StartsWith(TEXT("NS_RTS_AgentTemplate"));
    if (bGeneric)
        Source = LoadObject<UNiagaraSystem>(nullptr, TEXT("/Game/Unit/Shared/Renderer/HealthBars/NS_RTS_AgentTemplate.NS_RTS_AgentTemplate"));
    if (!Source)
    {
        Error = TEXT("The shared agent renderer health template is missing.");
        return false;
    }
    FString RendererKey = RendererClass->GetName();
    if (RendererKey == TEXT("Renderer_C") || RendererKey == TEXT("Renderer_Baked_C") || RendererKey == TEXT("Renderer_Assembly_C"))
    {
        FString UnitPkgPath = FPackageName::GetLongPackagePath(Unit->GetOutermost()->GetName());
        UnitPkgPath.RemoveFromStart(TEXT("/Game/Unit/"));
        UnitPkgPath.RemoveFromStart(TEXT("/Game/"));
        UnitPkgPath.ReplaceInline(TEXT("/"), TEXT("_"));
        if (!UnitPkgPath.IsEmpty())
        {
            RendererKey = UnitPkgPath;
        }
    }
    FString BaseName = bGeneric ? TEXT("NS_RTS_AgentTemplate_") + RendererKey : Source->GetName();
    double OffsetZ = 300.0;
    double ModelHalfHeight = 18.0;
    if (bGeneric && Renderer->AgentMesh)
    {
        const FBoxSphereBounds Bounds = Renderer->AgentMesh->GetBounds().TransformBy(Renderer->Offset);
        OffsetZ = (Bounds.Origin.Z + Bounds.BoxExtent.Z - Unit->Collider.Height * 0.5 - Unit->Collider.Radius) * Unit->Scaling.Scale;
        ModelHalfHeight = Bounds.BoxExtent.Z * Unit->Scaling.Scale;
    }
    const int32 ExistingSuffix = BaseName.Find(TEXT("_RTSHP"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
    if (ExistingSuffix != INDEX_NONE) BaseName.LeftInline(ExistingSuffix);
    const FString Folder = TEXT("/Game/Unit/Shared/Renderer/HealthBars");
    const FString AssetName = BaseName + FString::Printf(TEXT("_RTSHP%d"), Cells);
    const FString Target = Folder / AssetName;
    UNiagaraSystem* System = LoadObject<UNiagaraSystem>(nullptr, *(Target + TEXT(".") + AssetName));
    if (!System)
    {
        TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
        Params->SetStringField(TEXT("SourceAssetPath"), Source->GetPathName());
        Params->SetStringField(TEXT("PackagePath"), Folder);
        Params->SetStringField(TEXT("NewAssetName"), AssetName);
        Params->SetBoolField(TEXT("bSaveAssets"), bSaveAssets);
        if (!Command(TEXT("MCP_EffectDuplicateAsset"), Params)) return false;
        System = LoadObject<UNiagaraSystem>(nullptr, *(Target + TEXT(".") + AssetName));
    }
    // Bind the single agent mesh to its renderer owner so replacing a baked mesh cannot orphan the health-bar variant.
    for (const FNiagaraEmitterHandle& Handle : System->GetEmitterHandles())
    {
        if (Handle.GetName() != TEXT("AgentRenderer_VAT")) continue;
        FVersionedNiagaraEmitterData* EmitterData = Handle.GetEmitterData();
        if (!EmitterData) continue;
        for (UNiagaraRendererProperties* Properties : EmitterData->GetRenderers())
        {
            UNiagaraMeshRendererProperties* MeshRenderer = Cast<UNiagaraMeshRendererProperties>(Properties);
            if (!MeshRenderer || MeshRenderer->Meshes.Num() != 1
                || !MeshRenderer->MeshesBinding.ResolvedParameter.GetName().IsNone()) continue;
            FNiagaraParameterBinding& Binding = MeshRenderer->Meshes[0].MeshParameterBinding;
            if (!Binding.ResolvedParameter.GetName().IsNone()) continue;
            System->Modify();
            MeshRenderer->Modify();
            Binding.ResolvedParameter = FNiagaraVariableBase(FNiagaraTypeDefinition(UStaticMesh::StaticClass()), TEXT("User.AgentMesh"));
            Binding.AliasedParameter = Binding.ResolvedParameter;
            MeshRenderer->PostEditChange();
        }
    }
    TSharedPtr<FJsonObject> RendererPatch = MakeShared<FJsonObject>();
    RendererPatch->SetStringField(TEXT("target"), TEXT("renderer"));
    RendererPatch->SetStringField(TEXT("emitter"), TEXT("HealthBarRenderer_RTS"));
    RendererPatch->SetNumberField(TEXT("renderer_index"), 0);
    RendererPatch->SetStringField(TEXT("property"), TEXT("bCastShadows"));
    RendererPatch->SetStringField(TEXT("value_text"), TEXT("False"));
    TSharedPtr<FJsonObject> RendererWrite = MakeShared<FJsonObject>();
    TArray<TSharedPtr<FJsonValue>> RendererPatches = {MakeShared<FJsonValueObject>(RendererPatch)};
    if (bGeneric)
    {
        TSharedPtr<FJsonObject> MaterialPatch = MakeShared<FJsonObject>(*RendererPatch);
        MaterialPatch->SetStringField(TEXT("property"), TEXT("Material"));
        MaterialPatch->SetStringField(TEXT("value_text"), TEXT("Material'/Game/Unit/Shared/Materials/RTS/M_HealthBar_RTS.M_HealthBar_RTS'"));
        RendererPatches.Add(MakeShared<FJsonValueObject>(MaterialPatch));
        TSharedPtr<FJsonObject> BoundsPatch = MakeShared<FJsonObject>(*RendererPatch);
        BoundsPatch->SetStringField(TEXT("property"), TEXT("MaterialParameters"));
        BoundsPatch->SetStringField(TEXT("value_text"), FString::Printf(TEXT("(ScalarParameters=((MaterialParameterName=\"ModelHalfHeightUU\",Value=%.6f)))"), ModelHalfHeight));
        RendererPatches.Add(MakeShared<FJsonValueObject>(BoundsPatch));
    }
    RendererWrite->SetArrayField(TEXT("patches"), RendererPatches);
    TSharedPtr<FJsonObject> RendererParams = MakeShared<FJsonObject>();
    RendererParams->SetStringField(TEXT("SystemPath"), Target);
    RendererParams->SetStringField(TEXT("PatchJson"), ToJsonString(RendererWrite));
    RendererParams->SetBoolField(TEXT("bSaveAssets"), false);
    if (!Command(TEXT("MCP_NiagaraMergeWrite"), RendererParams)) return false;
    TArray<TSharedPtr<FJsonValue>> Operations;
    TArray<TSharedPtr<FJsonValue>> RemovedEdges;
    TSharedPtr<FJsonObject> ProgressArray = MakeShared<FJsonObject>();
    ProgressArray->SetStringField(TEXT("op"), TEXT("add_user_data_interface"));
    ProgressArray->SetStringField(TEXT("name"), TEXT("User.CommandProgressArray"));
    ProgressArray->SetStringField(TEXT("data_interface_class"), TEXT("/Script/Niagara.NiagaraDataInterfaceArrayFloat4"));
    Operations.Add(MakeShared<FJsonValueObject>(ProgressArray));
    for (const FString& Usage : {FString(TEXT("ParticleSpawnScript")), FString(TEXT("ParticleUpdateScript"))})
    {
        TSharedPtr<FJsonObject> Graph = MakeShared<FJsonObject>();
        Graph->SetStringField(TEXT("scope"), TEXT("emitter"));
        Graph->SetStringField(TEXT("emitter"), TEXT("HealthBarRenderer_RTS"));
        Graph->SetStringField(TEXT("script_usage"), Usage);
        Graph->SetBoolField(TEXT("include_nodes"), true);
        Graph->SetBoolField(TEXT("include_pins"), false);
        Graph->SetBoolField(TEXT("include_stack_inputs"), true);
        TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
        Params->SetStringField(TEXT("SystemPath"), Target);
        Params->SetStringField(TEXT("SelectorJson"), ToJsonString(Graph));
        TSharedPtr<FJsonObject> Read = Command(TEXT("MCP_NiagaraReadGraph"), Params);
        if (!Read) return false;
        const TArray<TSharedPtr<FJsonValue>>& Nodes = Read->GetArrayField(TEXT("graphs"))[0]->AsObject()->GetArrayField(TEXT("nodes"));
        const TSharedPtr<FJsonValue>* Module = Nodes.FindByPredicate([](const TSharedPtr<FJsonValue>& Value)
        {
            FString Function;
            return Value->AsObject()->TryGetStringField(TEXT("function_name"), Function)
                && Function.StartsWith(TEXT("NM_UpdateAgentHealthBarFromArray_GPU"));
        });
        if (!Module)
        {
            Error = TEXT("The renderer must use the shared RTS health emitter.");
            return false;
        }
        TSharedPtr<FJsonObject> Node = MakeShared<FJsonObject>();
        Node->SetStringField(TEXT("node_guid"), (*Module)->AsObject()->GetStringField(TEXT("node_guid")));
        Node->SetObjectField(TEXT("graph"), Graph);
        TSharedPtr<FJsonObject> Value = MakeShared<FJsonObject>();
        Value->SetStringField(TEXT("mode"), TEXT("local"));
        Value->SetStringField(TEXT("value_text"), FString::Printf(TEXT("(X=%.6f,Y=%.6f)"), Size.X, Size.Y));
        TSharedPtr<FJsonObject> Input = MakeShared<FJsonObject>();
        Input->SetStringField(TEXT("input"), TEXT("Scale"));
        Input->SetObjectField(TEXT("value"), Value);
        TSharedPtr<FJsonObject> Operation = MakeShared<FJsonObject>();
        Operation->SetStringField(TEXT("op"), TEXT("set_stack_inputs"));
        Operation->SetObjectField(TEXT("node"), Node);
        TArray<TSharedPtr<FJsonValue>> Inputs = {MakeShared<FJsonValueObject>(Input)};
        if (bGeneric)
        {
            TSharedPtr<FJsonObject> OffsetValue = MakeShared<FJsonObject>();
            OffsetValue->SetStringField(TEXT("mode"), TEXT("local"));
            OffsetValue->SetStringField(TEXT("value_text"), FString::Printf(TEXT("(Value=%.6f)"), OffsetZ));
            TSharedPtr<FJsonObject> OffsetInput = MakeShared<FJsonObject>();
            OffsetInput->SetStringField(TEXT("input"), TEXT("OffsetZ"));
            OffsetInput->SetObjectField(TEXT("value"), OffsetValue);
            Inputs.Add(MakeShared<FJsonValueObject>(OffsetInput));
        }
        Operation->SetArrayField(TEXT("inputs"), Inputs);
        Operations.Add(MakeShared<FJsonValueObject>(Operation));
        if (!ToJsonString(Read).Contains(TEXT("User.CommandProgressArray")))
        {
        	Operations.Append(Policy->GetObjectField(TEXT("progress_graph"))->GetArrayField(Usage));
        	RemovedEdges.Add(MakeShared<FJsonValueString>(
        		(*Module)->AsObject()->GetStringField(TEXT("node_guid")) + TEXT(".OutputMap->")
        		+ Read->GetArrayField(TEXT("graphs"))[0]->AsObject()->GetStringField(TEXT("output_node_guid")) + TEXT(".Out")));
        }
    }
    TSharedPtr<FJsonObject> Validation = MakeShared<FJsonObject>();
    Validation->SetBoolField(TEXT("require_ready_to_run"), true);
    Validation->SetArrayField(TEXT("allowed_removed_edges"), RemovedEdges);
    Validation->SetArrayField(TEXT("allowed_rapid_iteration_parameter_changes"), {
        MakeShared<FJsonValueString>(TEXT("Constants.HealthBarRenderer_RTS.NM_UpdateAgentHealthBarFromArray_GPU.Scale")),
        MakeShared<FJsonValueString>(TEXT("Constants.HealthBarRenderer_RTS.NM_UpdateAgentHealthBarFromArray_GPU001.Scale")),
        MakeShared<FJsonValueString>(TEXT("Constants.HealthBarRenderer_RTS.NM_UpdateAgentHealthBarFromArray_GPU.OffsetZ")),
        MakeShared<FJsonValueString>(TEXT("Constants.HealthBarRenderer_RTS.NM_UpdateAgentHealthBarFromArray_GPU001.OffsetZ"))});
    TSharedPtr<FJsonObject> Edit = MakeShared<FJsonObject>();
    Edit->SetArrayField(TEXT("operations"), Operations);
    Edit->SetObjectField(TEXT("validation"), Validation);
    TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
    Params->SetStringField(TEXT("SystemPath"), Target);
    Params->SetStringField(TEXT("EditJson"), ToJsonString(Edit));
    Params->SetBoolField(TEXT("bSaveAssets"), bSaveAssets);
    if (!Command(TEXT("MCP_NiagaraApplyGraphEdit"), Params)) return false;
    Params = MakeShared<FJsonObject>();
    Params->SetStringField(TEXT("TargetClassPath"), RendererClass->GetPathName());
    Params->SetStringField(TEXT("AgentMeshPath"), TEXT(""));
    Params->SetStringField(TEXT("NiagaraSystemPath"), System->GetPathName());
    Params->SetNumberField(TEXT("SubType"), Unit->SubType.Index);
    Params->SetBoolField(TEXT("bSaveAssets"), bSaveAssets);
    return Command(TEXT("MCP_SetClassDefaultProperties"), Params).IsValid();
#else
    return true;
#endif
}
