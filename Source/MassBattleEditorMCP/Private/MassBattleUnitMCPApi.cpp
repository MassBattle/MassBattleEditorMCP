// Copyright (c) 2025-2026 Winyunq. All rights reserved.
#include "MassBattleUnitMCPApi.h"
#include "Animation/AnimSequence.h"
#include "AssetRegistry/AssetRegistryHelpers.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "Components/ArrowComponent.h"
#include "Components/ChildActorComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "DataAssets/MassBattleAgentConfigDataAsset.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Engine/Engine.h"
#include "Engine/SCS_Node.h"
#include "Engine/SimpleConstructionScript.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshSocket.h"
#include "Engine/Texture2D.h"
#include "GLTFAccessor.h"
#include "GLTFAsset.h"
#include "GLTFReader.h"
#include "HAL/FileManager.h"
#include "IAssetTools.h"
#include "InterchangeAssetImportData.h"
#include "Engine/Level.h"
#include "InterchangeGenericAssetsPipeline.h"
#include "InterchangeGenericAssetsPipelineSharedSettings.h"
#include "InterchangeMeshNode.h"
#include "InterchangeSceneNode.h"
#include "InterchangeMeshFactoryNode.h"
#include "InterchangeSkeletalMeshLodDataNode.h"
#include "InterchangeStaticMeshLodDataNode.h"
#include "InterchangeGenericMeshPipeline.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "InterchangeManager.h"
#include "InterchangeProjectSettings.h"
#include "JsonObjectConverter.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "MassBattleUnitSourceActor.h"
#include "MassBattleATTBakeLibrary.h"
#include "MassBattleATTDataAsset.h"
#include "MassBattleEnums.h"
#include "MassBattleFuncLibEd.h"
#include "MassBattleMCPBridge.h"
#include "MassBattleUnitSource.h"
#include "MaterialEditingLibrary.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceConstant.h"
#include "MeshDescription.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "MassBattleWardrobeSlotBridge.h"
#include "NiagaraEmitter.h"
#include "NiagaraEmitterHandle.h"
#include "NiagaraMeshRendererProperties.h"
#include "NiagaraScript.h"
#include "NiagaraSpriteRendererProperties.h"
#include "NiagaraSystem.h"
#include "ObjectTools.h"
#include "PhysicsEngine/BodySetup.h"
#include "PropertyPathHelpers.h"
#include "Rendering/MassBattleAgentRenderer.h"
#include "Rendering/MassBattleSceneModel.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "StaticMeshCompiler.h"
#include "StaticMeshOperations.h"
#include "StaticMeshResources.h"
#include "StructUtils/InstancedStruct.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UnrealType.h"

DEFINE_LOG_CATEGORY(LogMassBattleUnitMCPApi);

namespace MassBattleUnitMCP
{
static FString ToJsonString(const TSharedPtr<FJsonObject>& Root)
{
	FString Output;
	FJsonSerializer::Serialize(Root.ToSharedRef(), TJsonWriterFactory<>::Create(&Output));
	return Output;
}

static TSharedPtr<FJsonObject> MakeSuccess()
{
	TSharedPtr<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetBoolField(TEXT("success"), true);
	return Root;
}

static TSharedPtr<FJsonObject> ParseObject(const FString& Json)
{
	if (Json.TrimStartAndEnd().IsEmpty()) return MakeShared<FJsonObject>();
	TSharedPtr<FJsonObject> Object;
	FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Object);
	return Object;
}

static FString NormalizeObjectPath(FString Path)
{
	Path.TrimStartAndEndInline();
	FString Prefix, Quoted, Suffix;
	if (Path.Split(TEXT("'"), &Prefix, &Quoted))
	{
		Quoted.Split(TEXT("'"), &Path, &Suffix);
		Path.TrimStartAndEndInline();
	}
	if (Path.StartsWith(TEXT("/")) && !Path.Contains(TEXT(".")))
		Path += TEXT(".") + FPackageName::GetLongPackageAssetName(Path);
	return Path;
}

static IAssetRegistry& GetAssetRegistry()
{
	return FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
}

static IAssetTools& GetAssetTools()
{
	return FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools")).Get();
}

static FString Failure(const FString& Error)
{
	UE_LOG(LogMassBattleUnitMCPApi, Error, TEXT("%s"), *Error);
	auto Result = MakeShared<FJsonObject>();
	Result->SetBoolField(TEXT("success"), false);
	Result->SetStringField(TEXT("error"), Error);
	return ToJsonString(Result);
}

static bool SaveAsset(UObject* Asset)
{
	UPackage* Package = Asset->GetOutermost();
	Package->MarkPackageDirty();
	const FString Filename = FPackageName::LongPackageNameToFilename(Package->GetName(), FPackageName::GetAssetPackageExtension());
	FSavePackageArgs Args;
	Args.TopLevelFlags = RF_Public | RF_Standalone;
	return UPackage::SavePackage(Package, Asset, *Filename, Args);
}

static UMassBattleAgentConfigDataAsset* LoadUnit(const FString& UnitPath)
{
	const FString ObjectPath = NormalizeObjectPath(UnitPath);
	UObject* Loaded = FSoftObjectPath(ObjectPath).TryLoad();
	if (!Loaded) Loaded = LoadObject<UObject>(nullptr, *ObjectPath);
	if (AMassBattleUnitSource* Source = AMassBattleUnitSource::Resolve(Loaded)) return Source->UnitData;
	return Cast<UMassBattleAgentConfigDataAsset>(Loaded);
}

static TArray<FName> ParseRoots(const TSharedPtr<FJsonObject>& Options)
{
	TArray<FName> Roots;
	const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
	if (Options->TryGetArrayField(TEXT("roots"), Arr))
		for (const auto& V : *Arr) Roots.Add(FName(*V->AsString()));
	if (Roots.IsEmpty()) Roots.Add(FName(TEXT("/Game")));
	return Roots;
}

static TArray<FAssetData> ScanUnitAssets(const TSharedPtr<FJsonObject>& Options)
{
	TArray<FName> Roots = ParseRoots(Options);
	TArray<FString> RootStrings;
	for (const FName& R : Roots) RootStrings.Add(R.ToString());
	IAssetRegistry& Registry = GetAssetRegistry();
	Registry.ScanPathsSynchronous(RootStrings, true);
	FARFilter Filter;
	Filter.bRecursivePaths = true;
	Filter.bRecursiveClasses = true;
	Filter.PackagePaths = Roots;
	Filter.ClassPaths.Add(UMassBattleAgentConfigDataAsset::StaticClass()->GetClassPathName());
	TArray<FAssetData> Assets;
	Registry.GetAssets(Filter, Assets);
	Assets.Sort([](const FAssetData& A, const FAssetData& B) { return A.GetObjectPathString() < B.GetObjectPathString(); });
	return Assets;
}

static FProperty* ResolvePropertyPath(UObject* Object, const FString& Path, void*& OutValuePtr)
{
	TArray<FString> Parts;
	Path.ParseIntoArray(Parts, TEXT("."), false);
	for (int32 I = Parts.Num() - 1; I > 0; --I)
	{
		if (!Parts[I].IsNumeric()) continue;
		Parts[I - 1] += TEXT("[") + Parts[I] + TEXT("]");
		Parts.RemoveAt(I);
	}
	FCachedPropertyPath Native(FString::Join(Parts, TEXT(".")));
	Native.Resolve(Object);
	FProperty* Field = nullptr;
	for (int32 I = 0; I < Native.GetNumSegments(); ++I)
	{
		const auto& Seg = Native.GetSegment(I);
		Field = CastField<FProperty>(Seg.GetField().ToField());
		if (Seg.GetArrayIndex() != INDEX_NONE) Field = CastField<FArrayProperty>(Field)->Inner;
	}
	OutValuePtr = Native.GetCachedAddress();
	return Field;
}

static void ApplyJsonValueToProperty(FProperty* Property, void* ValuePtr, const TSharedPtr<FJsonValue>& Value)
{
	const auto Import = FJsonObjectConverter::CustomImportCallback::CreateLambda(
		[](const TSharedPtr<FJsonValue>& Json, FProperty* Field, void* Dest)
		{
			const FStructProperty* Struct = CastField<FStructProperty>(Field);
			if (!Struct || Struct->Struct != FInstancedStruct::StaticStruct() || Json->Type != EJson::Object) return false;
			const auto Obj = Json->AsObject();
			if (Obj->HasField(TEXT("_structType"))) return false;
			auto Native = MakeShared<FJsonObject>();
			Native->Values = Obj->GetObjectField(TEXT("Value"))->Values;
			Native->SetStringField(TEXT("_structType"), Obj->GetStringField(TEXT("Struct")));
			FJsonObjectConverter::JsonValueToUProperty(MakeShared<FJsonValueObject>(Native), Field, Dest);
			return true;
		});
	FJsonObjectConverter::JsonValueToUProperty(Value, Property, ValuePtr, 0, 0, false, nullptr, &Import);
}

static void ApplyMergeObject(UObject* Target, const TSharedPtr<FJsonObject>& Obj, const FString& Prefix = TEXT(""))
{
	for (const auto& Pair : Obj->Values)
	{
		const FString Path = Prefix.IsEmpty() ? FString(Pair.Key) : (Prefix + TEXT(".") + Pair.Key);
		void* Ptr = nullptr;
		FProperty* Prop = ResolvePropertyPath(Target, Path, Ptr);
		const auto* SP = CastField<FStructProperty>(Prop);
		const bool bRecurse = Pair.Value->Type == EJson::Object && SP && SP->Struct != FInstancedStruct::StaticStruct()
			&& !SP->Struct->GetName().StartsWith(TEXT("Vector")) && !SP->Struct->GetName().StartsWith(TEXT("Rotator"))
			&& !SP->Struct->GetName().StartsWith(TEXT("Quat")) && !SP->Struct->GetName().StartsWith(TEXT("Transform"));
		if (bRecurse)
			ApplyMergeObject(Target, Pair.Value->AsObject(), Path);
		else
			ApplyJsonValueToProperty(Prop, Ptr, Pair.Value);
	}
}

static TSharedPtr<FJsonValue> PropertyToJsonValue(FProperty* Property, const void* ValuePtr, int32 Depth);

static TSharedPtr<FJsonObject> InstancedStructToJson(const FInstancedStruct& Inst, int32 Depth)
{
	TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
	const UScriptStruct* Struct = Inst.GetScriptStruct();
	Obj->SetStringField(TEXT("Struct"), Struct ? Struct->GetPathName() : FString());
	if (!Inst.IsValid() || !Struct) return Obj;
	TSharedPtr<FJsonObject> Val = MakeShared<FJsonObject>();
	for (TFieldIterator<FProperty> It(Struct); It; ++It)
		Val->SetField(It->GetName(), PropertyToJsonValue(*It, It->ContainerPtrToValuePtr<void>(Inst.GetMemory()), Depth - 1));
	Obj->SetObjectField(TEXT("Value"), Val);
	return Obj;
}

static TSharedPtr<FJsonValue> PropertyToJsonValue(FProperty* Property, const void* ValuePtr, int32 Depth)
{
	if (Property->IsA<FBoolProperty>() || Property->IsA<FNumericProperty>() || Property->IsA<FEnumProperty>()
		|| Property->IsA<FStrProperty>() || Property->IsA<FTextProperty>() || Property->IsA<FNameProperty>())
		return FJsonObjectConverter::UPropertyToJsonValue(Property, ValuePtr);
	if (auto* SoftObj = CastField<FSoftObjectProperty>(Property))
		return MakeShared<FJsonValueString>(SoftObj->GetPropertyValue(ValuePtr).ToString());
	if (auto* SoftCls = CastField<FSoftClassProperty>(Property))
		return MakeShared<FJsonValueString>(SoftCls->GetPropertyValue(ValuePtr).ToString());
	if (auto* ObjProp = CastField<FObjectPropertyBase>(Property))
	{
		UObject* O = ObjProp->GetObjectPropertyValue(ValuePtr);
		return MakeShared<FJsonValueString>(O ? O->GetPathName() : FString());
	}
	if (auto* StructProp = CastField<FStructProperty>(Property))
	{
		if (StructProp->Struct == FInstancedStruct::StaticStruct())
			return MakeShared<FJsonValueObject>(InstancedStructToJson(*static_cast<const FInstancedStruct*>(ValuePtr), Depth));
		if (Depth <= 0)
		{
			FString Text;
			Property->ExportTextItem_Direct(Text, ValuePtr, nullptr, nullptr, PPF_None);
			return MakeShared<FJsonValueString>(Text);
		}
		TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
		for (TFieldIterator<FProperty> It(StructProp->Struct); It; ++It)
			Obj->SetField(It->GetName(), PropertyToJsonValue(*It, It->ContainerPtrToValuePtr<void>(ValuePtr), Depth - 1));
		return MakeShared<FJsonValueObject>(Obj);
	}
	if (auto* ArrProp = CastField<FArrayProperty>(Property))
	{
		FScriptArrayHelper Helper(ArrProp, ValuePtr);
		TArray<TSharedPtr<FJsonValue>> Arr;
		for (int32 I = 0; I < Helper.Num(); ++I)
			Arr.Add(PropertyToJsonValue(ArrProp->Inner, Helper.GetRawPtr(I), Depth - 1));
		return MakeShared<FJsonValueArray>(Arr);
	}
	FString Text;
	Property->ExportTextItem_Direct(Text, ValuePtr, nullptr, nullptr, PPF_None);
	return MakeShared<FJsonValueString>(Text);
}

static void AddSchemaFields(TArray<TSharedPtr<FJsonValue>>& Out, UStruct* Struct, const FString& Prefix, int32 Depth)
{
	for (TFieldIterator<FProperty> It(Struct); It; ++It)
	{
		const FString Path = Prefix.IsEmpty() ? It->GetName() : Prefix + TEXT(".") + It->GetName();
		TSharedPtr<FJsonObject> Item = MakeShared<FJsonObject>();
		Item->SetStringField(TEXT("name"), It->GetName());
		Item->SetStringField(TEXT("path"), Path);
		Item->SetStringField(TEXT("type"), It->GetCPPType());
		Out.Add(MakeShared<FJsonValueObject>(Item));
		if (Depth > 0)
			if (auto* S = CastField<FStructProperty>(*It))
				AddSchemaFields(Out, S->Struct, Path, Depth - 1);
	}
}

static FString EscapeCsv(const FString& Value)
{
	FString S = Value;
	S.ReplaceInline(TEXT("\""), TEXT("\"\""));
	return TEXT("\"") + S + TEXT("\"");
}


static FVector ModelSize(const UMassBattleAgentConfigDataAsset& Unit, FVector* MeshSize = nullptr)
{
	const auto* Renderer = Unit.Visualize.RendererClass.LoadSynchronous()->GetDefaultObject<AMassBattleAgentRenderer>();
	UStaticMesh* Mesh = Renderer->AgentMesh.Get();
	FStaticMeshCompilingManager::Get().FinishCompilation({ Mesh });
	const FVector Size = FVector(Mesh->GetRenderData()->Bounds.BoxExtent) * 2.0 * Renderer->Offset.GetScale3D().GetAbs();
	if (MeshSize) *MeshSize = Size;
	return Size * FVector(Unit.Visualize.Transform.GetScale3D()).GetAbs() * Unit.Scaling.Scale;
}

static TMap<FString, FTransform> ReleasePose(GLTF::FAsset& Scene, const FString& PoseClipName, TMap<int32, FTransform>& Worlds)
{
	if (!PoseClipName.IsEmpty())
	if (const auto* Idle = Scene.Animations.FindByPredicate([&](const GLTF::FAnimation& Clip) { return Clip.Name == PoseClipName; }))
	for (const auto& Channel : Idle->Channels)
	{
		auto& Local = Scene.Nodes[Channel.Target.Node.Index].Transform;
		const auto& Keys = Idle->Samplers[Channel.Sampler].Output;
		using EPath = GLTF::FAnimation::EPath;
		if (Channel.Target.Path == EPath::Rotation)
		{
			TArray<FVector4f> V;
			Keys.GetQuatArray(V);
			Local.SetRotation(FQuat(V[0].X, V[0].Y, V[0].Z, V[0].W));
		}
		else if (Channel.Target.Path == EPath::Translation || Channel.Target.Path == EPath::Scale)
		{
			TArray<FVector3f> V;
			Keys.GetCoordArray(V);
			if (Channel.Target.Path == EPath::Translation) Local.SetTranslation(FVector(V[0]));
			else Local.SetScale3D(FVector(V[0]));
		}
	}
	TMap<FString, FTransform> Pose;
	auto Visit = [&](auto&& Self, int32 Index, FTransform Parent) -> void
	{
		const auto& Node = Scene.Nodes[Index];
		FTransform World = Node.Transform;
		World.ScaleTranslation(100.0);
		World *= Parent;
		Worlds.Add(Index, World);
		Pose.Add(Node.Name, World);
		for (int32 Child : Node.Children) Self(Self, Child, World);
	};
	if (!Scene.Scenes.IsEmpty())
		for (int32 Root : Scene.Scenes[0].Nodes) Visit(Visit, Root, FTransform::Identity);
	return Pose;
}

static TSharedPtr<FJsonObject> LoadDefaultModelImportConfig()
{
	FString Json;
	FFileHelper::LoadFileToString(Json, *FPaths::Combine(FPaths::ProjectConfigDir(), TEXT("MassBattleUnitStyles"), TEXT("default_style.json")));
	return ParseObject(Json)->GetObjectField(TEXT("model_import"));
}

// Full release export. Every mesh and clip comes from the current BP scene.
namespace ReleaseScene
{
template<typename T>
static T* Output(const FString& Folder, const FString& Name, TArray<UObject*>& Save)
{
	const FString PackageName = Folder / Name;
	UPackage* Package = CreatePackage(*PackageName);
	Package->FullyLoad();
	T* Asset = FindObject<T>(Package, *Name);
	if (!Asset)
	{
		Asset = NewObject<T>(Package, FName(*Name), RF_Public | RF_Standalone | RF_Transactional);
		FAssetRegistryModule::AssetCreated(Asset);
	}
	Asset->Modify();
	Save.AddUnique(Asset);
	return Asset;
}

// Collect every displayed mesh directly from the spawned BP scene with its actual rendered transform.
static TArray<FMassBattleScenePart> PartsFromActor(AActor* PreviewActor)
{
	TArray<FMassBattleScenePart> Parts;
	auto Visit = [&](auto&& Self, USceneComponent* Component, int32 ParentPart, FName Bone, const FTransform& FromBone) -> void
	{
		if (!Component || !Component->IsVisible()) return;
		const FTransform Local = Bone.IsNone() ? Component->GetComponentTransform() : Component->GetRelativeTransform() * FromBone;
		int32 NextParentPart = ParentPart;
		if (auto* Mesh = Cast<UMeshComponent>(Component))
		{
			const auto* Static = Cast<UStaticMeshComponent>(Mesh);
			const auto* Skel = Cast<USkeletalMeshComponent>(Mesh);
			if ((Static && Static->GetStaticMesh()) || (Skel && Skel->GetSkeletalMeshAsset()))
			{
				auto& Part = Parts.AddDefaulted_GetRef();
				Part.Component = Mesh;
				Part.Local = Local;
				Part.ParentPart = ParentPart;
				Part.ParentBone = Bone;
				NextParentPart = Parts.Num() - 1;
			}
		}
		for (USceneComponent* Child : Component->GetAttachChildren())
		{
			const FName Socket = Child->GetAttachSocketName();
			if (Socket.IsNone()) Self(Self, Child, ParentPart, Bone, Local);
			else Self(Self, Child, NextParentPart, Socket, FTransform::Identity);
		}
	};
	Visit(Visit, PreviewActor->GetRootComponent(), INDEX_NONE, NAME_None, FTransform::Identity);
	return Parts;
}

static FString AnimationTrackUid(UAnimSequence* Sequence, FString* OutLabel = nullptr)
{
	const auto* Import = Cast<UInterchangeAssetImportData>(Sequence->AssetImportData);
	const auto* Factory = Import ? Import->GetStoredNode(Import->NodeUniqueID) : nullptr;
	if (!Factory) return FString();
	if (OutLabel) *OutLabel = Factory->GetDisplayLabel();
	TArray<FString> Uids;
	Factory->GetTargetNodeUids(Uids);
	for (const FString& Uid : Uids)
		if (Uid.StartsWith(TEXT("\\SkeletalAnimation\\"))) return Uid;
	return FString();
}

static bool ParseAnimationIndex(const FString& TrackUid, int32& OutIndex)
{
	FString Prefix, Index;
	if (!TrackUid.Split(TEXT("_"), &Prefix, &Index, ESearchCase::CaseSensitive, ESearchDir::FromEnd)) return false;
	OutIndex = FCString::Atoi(*Index);
	return true;
}

// Interchange stores the source animation index at the end of each track UID.
// The same clip has different asset names on different skeletons.
static FFoundAnimSequences Sync(UMassBattleATTDataAsset* Data, TArray<FMassBattleScenePart>& Parts, const TMap<FName, FString>& AnimBuckets)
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
		FString MeshFolder = FPackageName::GetLongPackagePath(Mesh->GetOutermost()->GetName());
		if (FPackageName::GetShortName(MeshFolder).Equals(TEXT("SkeletalMeshes"), ESearchCase::IgnoreCase))
			MeshFolder = FPackageName::GetLongPackagePath(MeshFolder);
		Folders.Add(FName(*MeshFolder));
		if (UAnimationAsset* ActiveAnim = Skin->AnimationData.AnimToPlay)
			Folders.Add(FName(*FPackageName::GetLongPackagePath(ActiveAnim->GetOutermost()->GetName())));
	}
	TMap<int32, TMap<USkeleton*, UAnimSequence*>> Clips;
	int32 NextIndex = 0;
	for (FName Folder : Folders)
	{
		TArray<FAssetData> Assets;
		GetAssetRegistry().GetAssetsByPath(Folder, Assets, true);
		for (const FAssetData& Asset : Assets)
		{
			if (Asset.AssetClassPath != UAnimSequence::StaticClass()->GetClassPathName()) continue;
			auto* Sequence = CastChecked<UAnimSequence>(Asset.GetAsset());
			if (!Skeletons.Contains(Sequence->GetSkeleton())) continue;
			const FString TrackUid = AnimationTrackUid(Sequence);
			int32 ParsedIdx = 0;
			const int32 ClipIdx = ParseAnimationIndex(TrackUid, ParsedIdx) ? ParsedIdx : -1 - NextIndex++;
			Clips.FindOrAdd(ClipIdx).Add(Sequence->GetSkeleton(), Sequence);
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
		FString Name = Sequence->GetName();
		FString Label;
		if (!AnimationTrackUid(Sequence, &Label).IsEmpty() && !Label.IsEmpty()) Name = Label;
		auto MatchesBucket = [&](FName Key, bool bPrefix) -> bool
		{
			const FString* Raw = AnimBuckets.Find(Key);
			if (!Raw) return false;
			TArray<FString> Tokens;
			Raw->ParseIntoArray(Tokens, TEXT(","), true);
			for (FString& Token : Tokens)
			{
				Token.TrimStartAndEndInline();
				if (!Token.IsEmpty() && (bPrefix ? Name.StartsWith(Token) : Name.Contains(Token))) return true;
			}
			return false;
		};
		auto* Bucket = &Found.Other;
		if (MatchesBucket(TEXT("idle"), true)) Bucket = &Found.Idle;
		else if (MatchesBucket(TEXT("move"), true)) Bucket = &Found.Move;
		else if (MatchesBucket(TEXT("attack"), true)) Bucket = &Found.Attack;
		else if (MatchesBucket(TEXT("death"), false)) Bucket = &Found.Death;
		else if (MatchesBucket(TEXT("hit"), false)) Bucket = &Found.Hit;
		else if (MatchesBucket(TEXT("fall"), false)) Bucket = &Found.Fall;
		else if (MatchesBucket(TEXT("appear"), false)) Bucket = &Found.Appear;
		Bucket->Add(Sequence);
		auto& Entry = Data->AnimSequences.AddDefaulted_GetRef();
		Entry.bEnabled = true;
		Entry.AnimSequence = Sequence;
	}
	return Found;
}

static void Surface(UMaterialInstanceConstant* MI, UMaterialInterface* Original, UMassBattleATTDataAsset* VAT, UTexture2D* Anim)
{
	auto Texture = [&](FName Key) -> UTexture*
	{
		UTexture* T = nullptr;
		if (Original) Original->GetTextureParameterValue(FMaterialParameterInfo(Key), T);
		return T;
	};
	UTexture* Color = Texture(TEXT("BaseColorTexture"));
	UTexture* Normal = Texture(TEXT("NormalTexture"));
	UTexture* ARM = Texture(TEXT("MetallicRoughnessTexture"));
	UTexture* AO = Texture(TEXT("OcclusionTexture"));
	FLinearColor Tint = FLinearColor::White;
	if (Original) Original->GetVectorParameterValue(FMaterialParameterInfo(TEXT("BaseColorFactor")), Tint);

	MI->ScalarParameterValues.Reset();
	MI->VectorParameterValues.Reset();
	MI->TextureParameterValues.Reset();

	for (auto Assoc : { EMaterialParameterAssociation::GlobalParameter, EMaterialParameterAssociation::LayerParameter })
	{
		UMassBattleATTBakeLibrary::UpdateMaterialInstanceFromDataAsset(VAT, MI, Assoc);
	}

	FStaticParameterSet StaticParams;
	MI->GetStaticParameterValues(StaticParams);
	for (auto Assoc : { EMaterialParameterAssociation::GlobalParameter, EMaterialParameterAssociation::LayerParameter })
	{
		auto Param = [Assoc](FName N) { return FMaterialParameterInfo(N, Assoc, Assoc == EMaterialParameterAssociation::LayerParameter ? 0 : INDEX_NONE); };
		auto Switch = [&](FName N, bool V)
		{
			const FMaterialParameterInfo Info = Param(N);
			for (FStaticSwitchParameter& P : StaticParams.StaticSwitchParameters)
			{
				if (P.ParameterInfo == Info) { P.Value = V; P.bOverride = true; return; }
			}
			FStaticSwitchParameter& P = StaticParams.StaticSwitchParameters.AddDefaulted_GetRef();
			P.ParameterInfo = Info;
			P.Value = V;
			P.bOverride = true;
		};
		Switch(TEXT("UseVAT"), true); Switch(TEXT("BoneMode"), true); Switch(TEXT("LegacyAnimData"), false);
		Switch(TEXT("UseColorTex"), Color != nullptr); Switch(TEXT("UseNormalTex"), Normal != nullptr);
		Switch(TEXT("UseARMTex"), ARM != nullptr); Switch(TEXT("UseAOTex"), AO && AO != ARM);
		Switch(TEXT("UseTeamColorTint"), false);
		MI->SetVectorParameterValueEditorOnly(Param(TEXT("Color")), Tint);
		if (Color) MI->SetTextureParameterValueEditorOnly(Param(TEXT("BaseColorTex")), Color);
		if (Normal) MI->SetTextureParameterValueEditorOnly(Param(TEXT("NormalTex")), Normal);
		if (ARM) MI->SetTextureParameterValueEditorOnly(Param(TEXT("ARMTex")), ARM);
		if (AO) MI->SetTextureParameterValueEditorOnly(Param(TEXT("AOTex")), AO);
		MI->SetTextureParameterValueEditorOnly(Param(TEXT("AnimDataTex")), Anim);
		MI->SetScalarParameterValueEditorOnly(Param(TEXT("NumFrames")), VAT->NumFrames);
		for (const auto& Pair : TArray<TPair<FName, FName>>{
			{ TEXT("MetallicFactor"), TEXT("Metallic") },
			{ TEXT("RoughnessFactor"), TEXT("Roughness") },
			{ TEXT("SpecularFactor"), TEXT("Specular") },
			{ TEXT("OcclusionStrength"), TEXT("AO") } })
		{
			float V = 1.f;
			if (Original && Original->GetScalarParameterValue(FMaterialParameterInfo(Pair.Key), V))
				MI->SetScalarParameterValueEditorOnly(Param(Pair.Value), Pair.Key == TEXT("SpecularFactor") ? V * 0.5f : V);
		}
	}
	MI->UpdateStaticPermutation(StaticParams);
	MI->PostEditChange();
}
}

static void StoreAnimationBuckets(AMassBattleUnitSource* Source, const FJsonObject& BucketsObj)
{
	Source->Modify();
	Source->AnimationBuckets.Reset();
	for (const auto& Pair : BucketsObj.Values)
	{
		TArray<FString> Tokens;
		for (const auto& V : Pair.Value->AsArray()) Tokens.Add(V->AsString());
		Source->AnimationBuckets.Add(FName(*Pair.Key), FString::Join(Tokens, TEXT(",")));
	}
}

static UNiagaraSystem* BuildUnitNiagaraSystem(const FString& Folder, const FString& AssetName, UStaticMesh* Mesh, UNiagaraSystem* NSTemplate, TArray<UObject*>& Assets)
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
	const auto LogFn = [](const FString& Msg) { UE_LOG(LogMassBattleUnitMCPApi, Log, TEXT("%s"), *Msg); };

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
	Assets.AddUnique(NewNS);
	return NewNS;
}


static void ApplyUnitHealthBarPolicy(UNiagaraSystem* System, const UMassBattleAgentConfigDataAsset& Unit, const AMassBattleAgentRenderer& CDO, bool bSaveAssets)
{
	const FString PolicyPath = FPaths::ProjectDir() / GetDefault<UMassBattleUnitSourceSettings>()->HealthBarPolicyPath;
	FString PolicyText;
	FFileHelper::LoadFileToString(PolicyText, *PolicyPath);
	const TSharedPtr<FJsonObject> Policy = ParseObject(PolicyText);
	const TSharedPtr<FJsonObject> RendererCfg = Policy->GetObjectField(TEXT("renderer"));
	const FString EmitterName = RendererCfg->GetStringField(TEXT("emitter"));
	const FString ModulePrefix = RendererCfg->GetStringField(TEXT("module_prefix"));
	const FString MaterialRef = RendererCfg->GetStringField(TEXT("material"));
	const double CellSize = Policy->GetObjectField(TEXT("bar"))->GetNumberField(TEXT("thickness_uu"));
	const int32 Cells = FMath::CeilToInt(FMath::Loge(static_cast<double>(Unit.Health.Maximum) + 1.0));
	const FVector2f Size(static_cast<float>(Cells * CellSize), static_cast<float>(3.0 * CellSize));

	const FBoxSphereBounds Bounds = CDO.AgentMesh->GetBounds().TransformBy(CDO.Offset);
	const float OffsetZ = static_cast<float>((Bounds.Origin.Z + Bounds.BoxExtent.Z - Unit.Collider.Height * 0.5 - Unit.Collider.Radius) * Unit.Scaling.Scale);
	const float ModelHalfHeight = static_cast<float>(Bounds.BoxExtent.Z * Unit.Scaling.Scale);

	FVersionedNiagaraEmitterData* EmitterData = nullptr;
	for (const FNiagaraEmitterHandle& Handle : System->GetEmitterHandles())
	{
		if (Handle.GetName().ToString() == EmitterName)
		{
			EmitterData = Handle.GetEmitterData();
			break;
		}
	}

	auto* SpriteRenderer = CastChecked<UNiagaraSpriteRendererProperties>(EmitterData->GetRenderers()[0]);
	SpriteRenderer->Modify();
	SpriteRenderer->bCastShadows = false;
	SpriteRenderer->Material = LoadObject<UMaterialInterface>(nullptr, *MaterialRef);
	SpriteRenderer->MaterialParameters.ScalarParameters.Reset();
	FNiagaraRendererMaterialScalarParameter& HalfHeightParam = SpriteRenderer->MaterialParameters.ScalarParameters.AddDefaulted_GetRef();
	HalfHeightParam.MaterialParameterName = TEXT("ModelHalfHeightUU");
	HalfHeightParam.Value = ModelHalfHeight;

	const FString ParamPrefix = FString::Printf(TEXT("Constants.%s.%s"), *EmitterName, *ModulePrefix);
	for (ENiagaraScriptUsage Usage : { ENiagaraScriptUsage::ParticleSpawnScript, ENiagaraScriptUsage::ParticleUpdateScript })
	{
		UNiagaraScript* Script = EmitterData->GetScript(Usage, FGuid());
		Script->Modify();
		TArray<FNiagaraVariable> Vars;
		Script->RapidIterationParameters.GetParameters(Vars);
		for (const FNiagaraVariable& Var : Vars)
		{
			const FString VarName = Var.GetName().ToString();
			if (!VarName.StartsWith(ParamPrefix)) continue;
			if (VarName.EndsWith(TEXT(".Scale")))
			{
				Script->RapidIterationParameters.SetParameterValue(Size, Var);
			}
			else if (VarName.EndsWith(TEXT(".OffsetZ")))
			{
				Script->RapidIterationParameters.SetParameterValue(OffsetZ, Var);
			}
		}
	}

	System->MarkPackageDirty();
	if (bSaveAssets) SaveAsset(System);
}

static bool BakeReleaseScene(AMassBattleUnitSource* Source, AActor* PreviewActor, TArray<UObject*>& Assets, FString& BakeError)
{
	const FString Folder = FPackageName::GetLongPackagePath(Source->ExportPath);
	auto Parts = ReleaseScene::PartsFromActor(PreviewActor);

	auto* VAT = ReleaseScene::Output<UMassBattleATTDataAsset>(Folder, TEXT("VAT_Unit"), Assets);
	auto* Mesh = ReleaseScene::Output<UStaticMesh>(Folder, TEXT("SM_Unit"), Assets);
	VAT->StaticMesh = Mesh;
	VAT->Mode = EMassBattleATTMode::Bone;
	VAT->BonePositionTexture = ReleaseScene::Output<UTexture2D>(Folder, TEXT("VAT_Unit_BonePosition"), Assets);
	VAT->BoneRotationTexture = ReleaseScene::Output<UTexture2D>(Folder, TEXT("VAT_Unit_BoneRotation"), Assets);
	VAT->BoneWeightTexture = ReleaseScene::Output<UTexture2D>(Folder, TEXT("VAT_Unit_BoneWeights"), Assets);
	VAT->Modify();

	const auto Clips = ReleaseScene::Sync(VAT, Parts, Source->AnimationBuckets);
	if (!UMassBattleATTBakeLibrary::BakeSourceScene(VAT, Parts, 1.0f, BakeError)) return false;

	auto* Anim = UMassBattleFuncLibEd::CreateAnimDataTexture(VAT->Animations, Folder, TEXT("AnimDataTex_Unit"));
	Assets.Append({ VAT, Mesh, Anim, VAT->GetBonePositionTexture(), VAT->GetBoneRotationTexture(), VAT->GetBoneWeightTexture() });

	const auto* ExportSettings = GetDefault<UMassBattleUnitSourceSettings>();
	auto* Master = (Source->VATMasterMaterialOverride.IsNull() ? ExportSettings->VATMasterMaterial : Source->VATMasterMaterialOverride).LoadSynchronous();
	auto& Slots = Mesh->GetStaticMaterials();
	for (int32 I = 0; I < Slots.Num(); ++I)
	{
		auto* Mat = ReleaseScene::Output<UMaterialInstanceConstant>(Folder, FString::Printf(TEXT("MI_VAT_%d"), I), Assets);
		Mat->SetParentEditorOnly(Master);
		ReleaseScene::Surface(Mat, Slots[I].MaterialInterface, VAT, Anim);
		Mesh->SetMaterial(I, Mat);
	}
	TArray<FAssetData> ExistingAssets, StaleMats;
	GetAssetRegistry().GetAssetsByPath(FName(*Folder), ExistingAssets, false);
	for (const FAssetData& Asset : ExistingAssets)
	{
		const FString Name = Asset.AssetName.ToString();
		if (!Name.StartsWith(TEXT("MI_VAT_"))) continue;
		const FString Suffix = Name.RightChop(7);
		if (Suffix.IsNumeric() && FCString::Atoi(*Suffix) >= Slots.Num()) StaleMats.Add(Asset);
	}
	if (!StaleMats.IsEmpty()) ObjectTools::DeleteAssets(StaleMats, false);

	auto* NSTemplate = (Source->NiagaraSystemTemplateOverride.IsNull() ? ExportSettings->NiagaraSystemTemplate : Source->NiagaraSystemTemplateOverride).LoadSynchronous();
	auto* NewNS = BuildUnitNiagaraSystem(Folder, TEXT("NS_Unit"), Mesh, NSTemplate, Assets);
	auto* TemplateBP = (Source->RendererBlueprintTemplateOverride.IsNull() ? ExportSettings->RendererBlueprintTemplate : Source->RendererBlueprintTemplateOverride).LoadSynchronous();
	auto* RendererBP = LoadObject<UBlueprint>(nullptr, *(Folder / TEXT("Renderer.Renderer")), nullptr, LOAD_NoWarn);
	if (!RendererBP)
	{
		RendererBP = CastChecked<UBlueprint>(GetAssetTools().DuplicateAsset(TEXT("Renderer"), Folder, TemplateBP));
	}
	auto* CDO = CastChecked<AMassBattleAgentRenderer>(RendererBP->GeneratedClass->GetDefaultObject());
	RendererBP->Modify();
	CDO->Modify();
	CDO->Offset = FTransform::Identity;
	CDO->NumCombinations = 1;
	CDO->NumGroupSlots = 1;
	CDO->SlotCombinationMap = TArray<int32>({ 1 });
	CDO->SlotRandomOffsets = TArray<int32>({ 0, 0 });
	CDO->SlotRandomValues = TArray<int32>({ 0 });
	CDO->NiagaraSystemAsset = NewNS;
	CDO->AgentMesh = Mesh;
	CDO->BoneAnimDataAsset = VAT;
	CDO->ExtraBoneStreams.Reset();
	UMaterialInstanceConstant* FirstBoneMIC = nullptr;
	CDO->BoneRendererMaterials.Reset();
	FMassBattleBoneRendererMaterials RendererMaterials;
	RendererMaterials.PartIndex = 0;
	RendererMaterials.VersionIndex = 0;
	RendererMaterials.SectionMaterials.Reserve(Slots.Num());
	for (const FStaticMaterial& SecMat : Slots)
	{
		RendererMaterials.SectionMaterials.Add(SecMat.MaterialInterface);
		if (!FirstBoneMIC) FirstBoneMIC = Cast<UMaterialInstanceConstant>(SecMat.MaterialInterface);
	}
	CDO->BoneBaseMaterial = FirstBoneMIC;
	CDO->BoneRendererMaterials.Add(MoveTemp(RendererMaterials));
	FBlueprintEditorUtils::MarkBlueprintAsModified(RendererBP);
	FKismetEditorUtilities::CompileBlueprint(RendererBP);
	CDO = RendererBP->GeneratedClass->GetDefaultObject<AMassBattleAgentRenderer>();
	Assets.AddUnique(RendererBP);

	auto& Unit = *Source->UnitData;
	Unit.Modify();
	Source->VATData = VAT;
	ApplyUnitHealthBarPolicy(NewNS, Unit, *CDO, false);
	Unit.Visualize.RendererClass = RendererBP->GeneratedClass.Get();
	Unit.AnimShared.AnimData = UMassBattleFuncLibEd::CreateAnimsDataFromSequences(VAT, Clips);
	return true;
}

// Use the BP's displayed LOD0 vertices. Component bounds include physics bodies
// and bounds extensions and cannot define the model's horizontal center or floor.
static FBox SourceBounds(UBlueprint* Blueprint)
{
	FPreviewScene Preview{ FPreviewScene::ConstructionValues() };
	FActorSpawnParameters Params;
	Params.ObjectFlags = RF_Transient;
	auto* Actor = Preview.GetWorld()->SpawnActor<AMassBattleUnitSource>(Blueprint->GeneratedClass, FTransform::Identity, Params);
	FBox Bounds(ForceInit);
	for (const auto& Part : ReleaseScene::PartsFromActor(Actor))
	{
		if (auto* Component = Cast<USkeletalMeshComponent>(Part.Component))
		{
			Component->TickAnimation(0.f, false);
			Component->RefreshBoneTransforms();
			Component->UpdateChildTransforms();
			const auto& LOD = Component->GetSkeletalMeshAsset()->GetResourceForRendering()->LODRenderData[0];
			TArray<FMatrix44f> Matrices;
			TArray<FVector3f> Positions;
			Component->GetCurrentRefToLocalMatrices(Matrices, 0);
			USkinnedMeshComponent::ComputeSkinnedPositions(Component, Positions, Matrices, LOD, *LOD.GetSkinWeightVertexBuffer());
			for (const FVector3f& P : Positions) Bounds += Component->GetComponentTransform().TransformPosition(FVector(P));
		}
		else
		{
			auto* Static = CastChecked<UStaticMeshComponent>(Part.Component);
			const auto& Positions = Static->GetStaticMesh()->GetRenderData()->LODResources[0].VertexBuffers.PositionVertexBuffer;
			for (uint32 V = 0; V < Positions.GetNumVertices(); ++V)
				Bounds += Static->GetComponentTransform().TransformPosition(FVector(Positions.VertexPosition(V)));
		}
	}
	return Bounds;
}

static TArray<TSharedPtr<FJsonValue>> AxesJson(const FVector& V)
{
	return { MakeShared<FJsonValueNumber>(V.X), MakeShared<FJsonValueNumber>(V.Y), MakeShared<FJsonValueNumber>(V.Z) };
}

// UE 5.9 InterchangeAssetImportData only retains FactoryNodes (not TranslatedNodes).
// Collect the raw target/LOD mesh UID strings stored on the factory node and match them
// against the glTF MeshNode UIDs generated by InterchangeGltfTranslator.
static void RegisterMesh(UObject* Mesh, const UAssetImportData* Data, TMap<FString, UObject*>& Assets)
{
	const auto* Import = CastChecked<UInterchangeAssetImportData>(Data);
	const UInterchangeBaseNode* Factory = Import->GetStoredNode(Import->NodeUniqueID);
	if (!Factory) return;
	TArray<FString> Targets;
	Factory->GetTargetNodeUids(Targets);
	for (const FString& Uid : Targets) Assets.Add(Uid, Mesh);
	if (const auto* MeshFactory = Cast<UInterchangeMeshFactoryNode>(Factory))
	{
		TArray<FString> LodUids;
		MeshFactory->GetLodDataUniqueIds(LodUids);
		for (const FString& LodUid : LodUids)
		{
			const UInterchangeBaseNode* LodNode = Import->GetStoredNode(LodUid);
			TArray<FInterchangeLODMeshData> LodMeshes;
			if (const auto* SkelLod = Cast<UInterchangeSkeletalMeshLodDataNode>(LodNode))
				SkelLod->GetLODMeshDataArray(LodMeshes);
			else if (const auto* StatLod = Cast<UInterchangeStaticMeshLodDataNode>(LodNode))
				StatLod->GetLODMeshDataArray(LodMeshes);
			for (const FInterchangeLODMeshData& Entry : LodMeshes) Assets.Add(Entry.MeshUid, Mesh);
		}
	}
}

static int32 GetSkinRootJointIndex(const GLTF::FAsset& Scene, const GLTF::FSkinInfo& Skin)
{
	TArray<int32> AllJoints = Skin.Joints;
	AllJoints.Append(Skin.ProxyNodeIndices);
	int32 ClosestIndex = INDEX_NONE;
	int32 ClosestDepth = INT32_MAX;
	for (int32 NodeIndex : AllJoints)
	{
		int32 Cur = NodeIndex, Depth = 0;
		while (Scene.Nodes[Cur].ParentIndex != INDEX_NONE) { ++Depth; Cur = Scene.Nodes[Cur].ParentIndex; }
		if (Depth < ClosestDepth) { ClosestDepth = Depth; ClosestIndex = NodeIndex; }
	}
	return ClosestIndex;
}

static AMassBattleUnitSource* ImportReleaseModel(AMassBattleUnitSource* Source, const FString& Model,
	const FJsonObject& Cfg, const FString& PoseClip, TOptional<FVector> Origin, TArray<UObject*>& Imported, FString& Error)
{
	auto* Blueprint = CastChecked<UBlueprint>(Source->GetSourceAsset());
	const FString SceneFolder = Cfg.GetStringField(TEXT("shared_models_root")) / LexToString(FMD5Hash::HashFile(*Model));
	UE::Interchange::FScopedSourceData File(Model);
	FImportAssetParameters Params;
	Params.bIsAutomated = true;
	Params.bReplaceExisting = true;
	for (auto* Pipeline : UInterchangeProjectSettingsScript::GetPipelineStackFromSourceData(false, File.GetSourceData()))
	{
		if (auto* Assets = Cast<UInterchangeGenericAssetsPipeline>(Pipeline))
		{
			Assets->bSceneNameSubFolder = false;
			Assets->bAssetTypeSubFolders = true;
			Assets->ImportOffsetRotation = FRotator::ZeroRotator;
			Assets->ImportOffsetTranslation = FVector::ZeroVector;
			Assets->ImportOffsetUniformScale = 1.0f;
			Assets->MeshPipeline->CombineStaticMeshesBehavior = EInterchangeCombineStaticMeshesBehavior::DoNotCombine;
			Assets->MeshPipeline->CombineSkeletalMeshesBehavior = EInterchangeCombineSkeletalMeshesBehavior::DoNotCombine;
			auto& Meshes = *Assets->CommonMeshesProperties;
			Meshes.bBakeMeshes = false;
			Meshes.bBakePivotMeshes = false;
			Meshes.bConvertStaticsInBoneHierarchyToSkeletals = false;
			Meshes.bConvertStaticsWithAnimatedTransformToSkeletals = false;
		}
		Params.OverridePipelines.Add(FSoftObjectPath(Pipeline));
	}
	if (!UInterchangeManager::GetInterchangeManager().ImportAsset(SceneFolder, File.GetSourceData(), Params, Imported))
	{
		Error = TEXT("Interchange failed: ") + Model;
		return nullptr;
	}

	GLTF::FAsset Scene;
	GLTF::FFileReader().ReadFile(Model, false, false, Scene);

	TMap<FString, UObject*> Skins, Statics;
	TMap<USkeleton*, UAnimSequence*> PreviewClips;
	for (UObject* Asset : Imported)
	{
		if (auto* Skin = Cast<USkeletalMesh>(Asset)) RegisterMesh(Skin, Skin->GetAssetImportData(), Skins);
		else if (auto* Mesh = Cast<UStaticMesh>(Asset)) RegisterMesh(Mesh, Mesh->GetAssetImportData(), Statics);
		else if (auto* Clip = Cast<UAnimSequence>(Asset); Clip && !PoseClip.IsEmpty())
		{
			int32 ClipIdx = INDEX_NONE;
			if (ReleaseScene::ParseAnimationIndex(ReleaseScene::AnimationTrackUid(Clip), ClipIdx)
				&& Scene.Animations.IsValidIndex(ClipIdx) && Scene.Animations[ClipIdx].Name == PoseClip)
				PreviewClips.Add(Clip->GetSkeleton(), Clip);
		}
	}

	TMap<int32, FTransform> Worlds;
	const auto Pose = ReleasePose(Scene, PoseClip, Worlds);
	auto* SCS = Blueprint->SimpleConstructionScript.Get();
	Source->Modify();
	Source->Model->SetChildActorClass(nullptr);
	Source->GetRootComponent()->SetRelativeTransform(FTransform::Identity);
	Source->Model->SetRelativeTransform(FTransform::Identity);
	const TArray<USCS_Node*> OldNodes = SCS->GetAllNodes();
	for (auto* Node : OldNodes)
		if (Node->ComponentTemplate->IsA<UMeshComponent>()) SCS->RemoveNodeAndPromoteChildren(Node);

	// GLTFCore already maps front/left/up to UE +X/-Y/+Z. Keep the scene origin
	// under Model and use the same horizontal center and ground point as Three.
	TMap<int32, USCS_Node*> Joints;
	for (bool bSkinned : {true, false})
	for (const auto& Node : Scene.Nodes)
	{
		if (Node.MeshIndex == INDEX_NONE || !Worlds.Contains(Node.Index) || (Node.Skindex != INDEX_NONE) != bSkinned) continue;
		const FString MeshUid = bSkinned
			? TEXT("\\Mesh\\") + Scene.Meshes[Node.MeshIndex].UniqueId + TEXT("_") + Scene.Nodes[GetSkinRootJointIndex(Scene, Scene.Skins[Node.Skindex])].UniqueId
			: TEXT("\\Mesh\\") + Scene.Meshes[Node.MeshIndex].UniqueId;
		const auto& Lookup = bSkinned ? Skins : Statics;
		UObject* Asset = Lookup.FindRef(MeshUid);
		if (!Asset) Asset = Lookup.FindRef(Node.UniqueId);
		if (!Asset)
		{
			TArray<FString> SkinKeys, StaticKeys;
			for (const auto& P : Skins) SkinKeys.Add(P.Key + TEXT("->") + GetNameSafe(P.Value));
			for (const auto& P : Statics) StaticKeys.Add(P.Key + TEXT("->") + GetNameSafe(P.Value));
			Error = FString::Printf(TEXT("%s: no Interchange mesh for node %d (%s), mesh %d, skin %d (want=%s, Imported=%d, Skins=[%s], Statics=[%s])"),
				*Model, Node.Index, *Node.UniqueId, Node.MeshIndex, Node.Skindex, *MeshUid, Imported.Num(), *FString::Join(SkinKeys, TEXT(",")), *FString::Join(StaticKeys, TEXT(",")));
			return nullptr;
		}
		auto* Part = SCS->CreateNode(bSkinned ? USkeletalMeshComponent::StaticClass() : UStaticMeshComponent::StaticClass(),
			FName(*FString::Printf(TEXT("ModelPart_%d"), Node.Index)));
		auto* Template = CastChecked<UMeshComponent>(Part->ComponentTemplate);
		Template->SetMobility(EComponentMobility::Movable);
		FTransform Local = Worlds.FindChecked(Node.Index);
		USCS_Node* Parent = nullptr;
		if (bSkinned)
		{
			auto* Skin = CastChecked<USkeletalMesh>(Asset);
			auto* Component = CastChecked<USkeletalMeshComponent>(Template);
			Component->SetSkeletalMeshAsset(Skin);
			Component->SetAnimationMode(EAnimationMode::AnimationSingleNode);
			Component->AnimationData.AnimToPlay = PreviewClips.FindRef(Skin->GetSkeleton());
			Component->AnimationData.SavedPosition = 0.f;
			Component->AnimationData.bSavedPlaying = false;
			const auto& Rig = Scene.Skins[Node.Skindex];
			for (int32 Joint : Rig.Joints) Joints.Add(Joint, Part);
			const int32 Root = Scene.Nodes[Rig.Joints[0]].RootJointIndex;
			const int32 ParentIndex = Scene.Nodes[Root].ParentIndex;
			Local = ParentIndex == INDEX_NONE ? FTransform::Identity : Worlds.FindChecked(ParentIndex);
		}
		else
		{
			CastChecked<UStaticMeshComponent>(Template)->SetStaticMesh(CastChecked<UStaticMesh>(Asset));
			for (int32 I = Node.ParentIndex; I != INDEX_NONE; I = Scene.Nodes[I].ParentIndex)
			{
				Parent = Joints.FindRef(I);
				if (!Parent) continue;
				Part->AttachToName = FName(*Scene.Nodes[I].Name);
				Local = Local.GetRelativeTransform(Worlds.FindChecked(I));
				break;
			}
		}
		Template->SetRelativeTransform(Local);
		if (Parent) Parent->AddChildNode(Part);
		else
		{
			Part->SetParent(Source->Model);
			SCS->AddNode(Part);
		}
	}

	const FTransform* EndPtr = Pose.Find(Cfg.GetStringField(TEXT("muzzle_node")));
	const FTransform End = EndPtr ? *EndPtr : FTransform::Identity;
	auto& ModelUnit = *Source->UnitData;
	const FString YawNode = Cfg.GetStringField(TEXT("turret_yaw_node"));
	const FString PitchNode = Cfg.GetStringField(TEXT("barrel_pitch_node"));
	if (const FTransform* Yaw = Pose.Find(YawNode))
	{
		const FTransform* Pitch = Pose.Find(PitchNode);
		const FTransform PitchXform = Pitch ? *Pitch : *Yaw;
		const FTransform EffectSocket((End.GetLocation() - PitchXform.GetLocation()).GetSafeNormal().Rotation(), End.GetLocation());
		Source->TurretPivot->SetRelativeTransform(*Yaw);
		Source->BarrelPivot->SetRelativeTransform(PitchXform.GetRelativeTransform(*Yaw));
		Source->Muzzle->SetRelativeTransform(EffectSocket.GetRelativeTransform(PitchXform));
	}
	else
	{
		Source->TurretPivot->SetRelativeTransform(FTransform::Identity);
		Source->BarrelPivot->SetRelativeTransform(FTransform::Identity);
		Source->Muzzle->SetRelativeTransform(End);
	}
	const TSharedPtr<FJsonObject>* BucketsPtr = nullptr;
	if (Cfg.TryGetObjectField(TEXT("animation_buckets"), BucketsPtr)) StoreAnimationBuckets(Source, **BucketsPtr);

	Source->Modify();
	Source->Body->SetStaticMesh(nullptr);
	Source->Turret->SetStaticMesh(nullptr);
	Source->Barrel->SetStaticMesh(nullptr);
	ModelUnit.Visualize.Transform = FTransform3f::Identity;
	Source->VATDriver = FComponentReference();
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
	FKismetEditorUtilities::CompileBlueprint(Blueprint);
	Source = AMassBattleUnitSource::Resolve(Blueprint);

	// Earlier confirmed payloads store the model and scale but no pivot.
	if (!Origin.IsSet())
	{
		const FBox Bounds = SourceBounds(Blueprint);
		if (!Bounds.IsValid)
		{
			Error = TEXT("No displayed BP geometry for ") + Model;
			return nullptr;
		}
		Origin = FVector(Bounds.GetCenter().X, Bounds.GetCenter().Y, Bounds.Min.Z);
	}
	Source->Model->SetRelativeLocation(-Origin.GetValue());
	Source->TurretPivot->SetRelativeLocation(Source->TurretPivot->GetRelativeLocation() - Origin.GetValue());
	return Source;
}
} // namespace MassBattleUnitMCP


FString UMassBattleUnitMCPApi::DestroySourceUnit(AMassBattleUnitSource* Source)
{
	Source = AMassBattleUnitSource::Resolve(Source->GetSourceAsset());
	UMassBattleAgentConfigDataAsset* Exported = Source->ExportedUnit;
	Source->Modify();
	Source->ExportedUnit = nullptr;
	MassBattleUnitMCP::SaveAsset(Source->GetSourceAsset());
	ObjectTools::ForceDeleteObjects({ Exported }, false);
	Source->MarkPackageDirty();
	MassBattleUnitMCP::SaveAsset(Source->GetSourceAsset());
	return MassBattleUnitMCP::ToJsonString(MassBattleUnitMCP::MakeSuccess());
}

FString UMassBattleUnitMCPApi::MCP_UnitUpdateSource(const FString& SourcePath, bool bSaveAssets)
{
	return UpdateSource(AMassBattleUnitSource::Resolve(LoadObject<UBlueprint>(nullptr, *MassBattleUnitMCP::NormalizeObjectPath(SourcePath))), bSaveAssets);
}

FString UMassBattleUnitMCPApi::UpdateSource(AMassBattleUnitSource* Source, bool bSaveAssets, bool bRebakeVAT)
{
	const FString Destination = Source->ExportPath.IsEmpty()
		? GetDefault<UMassBattleUnitSourceSettings>()->ExportRoot / Source->GetSourceAsset()->GetName()
		: Source->ExportPath;
	const FString Name = FPackageName::GetLongPackageAssetName(Destination);
	auto* DestinationUnit = Cast<UMassBattleAgentConfigDataAsset>(LoadObject<UObject>(nullptr, *(Destination + TEXT(".") + Name), nullptr, LOAD_NoWarn));

	auto* Blueprint = CastChecked<UBlueprint>(Source->GetSourceAsset());
	FPreviewScene PreviewScene{ FPreviewScene::ConstructionValues() };
	FActorSpawnParameters SpawnParams;
	SpawnParams.ObjectFlags = RF_Transient;
	auto* SourcePreview = PreviewScene.GetWorld()->SpawnActor<AMassBattleUnitSource>(Blueprint->GeneratedClass, FTransform::Identity, SpawnParams);

	TArray<UObject*> AssetsToSave;
	const bool bBakeVAT = bRebakeVAT || !DestinationUnit;
	if (bBakeVAT)
	{
		FString Error;
		if (!MassBattleUnitMCP::BakeReleaseScene(Source, SourcePreview, AssetsToSave, Error))
			return MassBattleUnitMCP::Failure(Destination + TEXT(" BP -> MASS: ") + Error);
		Source->MarkPackageDirty();
		AssetsToSave.AddUnique(Source->GetSourceAsset());
	}

	UMassBattleAgentConfigDataAsset* ExportData = Source->UnitData;
	bool bExtensionHandled = false;
	FString ConversionError;
	AMassBattleUnitSourceActor::OnConvertSourceUnit().Broadcast(SourcePreview, ExportData, Destination, bSaveAssets, bExtensionHandled, ConversionError);

	if (!ConversionError.IsEmpty()) return MassBattleUnitMCP::Failure(ConversionError);
	UMassBattleAgentConfigDataAsset* ExportedUnit = DestinationUnit;
	bool bCreated = false;
	if (!ExportedUnit)
	{
		ExportedUnit = DuplicateObject<UMassBattleAgentConfigDataAsset>(ExportData, CreatePackage(*Destination), *Name);
		ExportedUnit->SetFlags(RF_Public | RF_Standalone);
		FAssetRegistryModule::AssetCreated(ExportedUnit);
		bCreated = true;
	}
	else
	{
		ExportedUnit->Modify();
		UEngine::FCopyPropertiesForUnrelatedObjectsParams CopyOptions;
		CopyOptions.bDoDelta = false;
		UEngine::CopyPropertiesForUnrelatedObjects(ExportData, ExportedUnit, CopyOptions);
		ExportedUnit->MarkPackageDirty();
	}
	if (bBakeVAT && Source->VATData) ExportedUnit->Animating.SampleRate = FMath::RoundToInt(Source->VATData->SampleRate);
	else if (UClass* RendererClass = ExportedUnit->Visualize.RendererClass.LoadSynchronous())
	{
		auto* CDO = CastChecked<AMassBattleAgentRenderer>(RendererClass->GetDefaultObject());
		MassBattleUnitMCP::ApplyUnitHealthBarPolicy(CDO->NiagaraSystemAsset, *ExportedUnit, *CDO, bSaveAssets);
	}

	if (bSaveAssets)
	{
		AssetsToSave.AddUnique(ExportedUnit);
		for (UObject* Asset : AssetsToSave)
			if (Asset && !MassBattleUnitMCP::SaveAsset(Asset))
				return MassBattleUnitMCP::Failure(TEXT("Cannot save ") + Asset->GetPathName());
	}

	auto Result = MassBattleUnitMCP::MakeSuccess();
	Result->SetStringField(TEXT("asset_path"), ExportedUnit->GetPathName());
	Result->SetBoolField(TEXT("saved"), bSaveAssets);
	Result->SetBoolField(TEXT("created"), bCreated);
	Result->SetBoolField(TEXT("vat_rebaked"), bBakeVAT);
	return MassBattleUnitMCP::ToJsonString(Result);
}

FString UMassBattleUnitMCPApi::MCP_UnitMergeUpdate(const FString& UnitPath, const FString& UnitDataJson, bool bSaveAssets)
{
	TSharedPtr<FJsonObject> MergeRoot = MassBattleUnitMCP::ParseObject(UnitDataJson);
	UMassBattleAgentConfigDataAsset* Unit = MassBattleUnitMCP::LoadUnit(UnitPath);
	if (!Unit)
	{
		const FString NormPath = MassBattleUnitMCP::NormalizeObjectPath(UnitPath);
		const FString PkgPath = NormPath.Left(NormPath.Find(TEXT("."), ESearchCase::CaseSensitive, ESearchDir::FromEnd));
		const FString AssetName = FPackageName::GetLongPackageAssetName(PkgPath);
		UBlueprint* NewBP = FKismetEditorUtilities::CreateBlueprint(AMassBattleUnitSource::StaticClass(),
			CreatePackage(*PkgPath), *AssetName, BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
		FAssetRegistryModule::AssetCreated(NewBP);
		AMassBattleUnitSource* NewSource = AMassBattleUnitSource::Resolve(NewBP);
		MergeRoot->TryGetStringField(TEXT("export_path"), NewSource->ExportPath);
		FBlueprintEditorUtils::MarkBlueprintAsModified(NewBP);
		if (bSaveAssets) MassBattleUnitMCP::SaveAsset(NewBP);
		Unit = NewSource->UnitData;
	}

	auto* Source = Unit->GetTypedOuter<AMassBattleUnitSource>();
	const TSharedPtr<FJsonObject>* OptPtr = nullptr;
	TSharedPtr<FJsonObject> Options = MergeRoot->TryGetObjectField(TEXT("options"), OptPtr) ? *OptPtr : MakeShared<FJsonObject>();
	bool bDryRun = false;
	Options->TryGetBoolField(TEXT("dry_run"), bDryRun);
	if (bDryRun) return MassBattleUnitMCP::ToJsonString(MassBattleUnitMCP::MakeSuccess());

	FString Model, ExportPath;
	double BpScale = 1.0;
	const bool bHasModel = MergeRoot->TryGetStringField(TEXT("source_glb"), Model);
	const bool bHasExportPath = MergeRoot->TryGetStringField(TEXT("export_path"), ExportPath);
	const auto ReadVector = [](const TArray<TSharedPtr<FJsonValue>>& V) { return FVector(V[0]->AsNumber(), V[1]->AsNumber(), V[2]->AsNumber()); };
	const TArray<TSharedPtr<FJsonValue>>* Axes = nullptr;
	const bool bHasBpScale = MergeRoot->TryGetNumberField(TEXT("bp_scale"), BpScale) || MergeRoot->TryGetArrayField(TEXT("bp_scale"), Axes);
	const FVector RootScale = Axes ? ReadVector(*Axes) : FVector(BpScale);
	TOptional<FVector> Origin;
	if (MergeRoot->TryGetArrayField(TEXT("preview_origin_uu"), Axes)) Origin = ReadVector(*Axes);

	const TSharedPtr<FJsonObject>* ImportPtr = nullptr;
	const TSharedPtr<FJsonObject> ImportCfg = Options->TryGetObjectField(TEXT("model_import"), ImportPtr) ? *ImportPtr : nullptr;
	TArray<UObject*> Imported;
	if (bHasModel)
	{
		FString PoseClip, Error;
		MergeRoot->TryGetStringField(TEXT("pose_clip"), PoseClip);
		Source = MassBattleUnitMCP::ImportReleaseModel(Source, Model, *(ImportCfg ? ImportCfg : MassBattleUnitMCP::LoadDefaultModelImportConfig()), PoseClip, Origin, Imported, Error);
		if (!Source) return MassBattleUnitMCP::Failure(Error);
		Unit = Source->UnitData;
	}

	const TSharedPtr<FJsonObject>* DataPtr = nullptr;
	if (MergeRoot->TryGetObjectField(TEXT("Data"), DataPtr))
	{
		Unit->Modify();
		MassBattleUnitMCP::ApplyMergeObject(Unit, *DataPtr);
	}

	if (Source)
	{
		if (bHasBpScale)
		{
			Source->Modify();
			Source->GetRootComponent()->Modify();
			Source->GetRootComponent()->SetRelativeScale3D(RootScale);
		}
		if (bHasExportPath) { Source->Modify(); Source->ExportPath = ExportPath; }
		const TSharedPtr<FJsonObject>* BucketsPtr = nullptr;
		if (ImportCfg && ImportCfg->TryGetObjectField(TEXT("animation_buckets"), BucketsPtr))
			MassBattleUnitMCP::StoreAnimationBuckets(Source, **BucketsPtr);
		auto* SourceBP = CastChecked<UBlueprint>(Source->GetSourceAsset());
		FBlueprintEditorUtils::MarkBlueprintAsModified(SourceBP);
		FKismetEditorUtilities::CompileBlueprint(SourceBP);
		Source = AMassBattleUnitSource::Resolve(SourceBP);
		if (bSaveAssets)
		{
			Imported.AddUnique(Source->GetSourceAsset());
			for (UObject* Obj : Imported)
				if (Obj && !MassBattleUnitMCP::SaveAsset(Obj))
					return MassBattleUnitMCP::Failure(TEXT("Cannot save ") + Obj->GetPathName());
			if (bHasModel) CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
		}
		auto Out = MassBattleUnitMCP::MakeSuccess();
		Out->SetStringField(TEXT("AssetPath"), SourceBP->GetPathName());
		return MassBattleUnitMCP::ToJsonString(Out);
	}

	if (UClass* RendererClass = Unit->Visualize.RendererClass.LoadSynchronous())
	{
		auto* CDO = CastChecked<AMassBattleAgentRenderer>(RendererClass->GetDefaultObject());
		MassBattleUnitMCP::ApplyUnitHealthBarPolicy(CDO->NiagaraSystemAsset, *Unit, *CDO, bSaveAssets);
	}
	if (bSaveAssets) MassBattleUnitMCP::SaveAsset(Unit);
	auto Root = MassBattleUnitMCP::MakeSuccess();
	Root->SetStringField(TEXT("asset_path"), Unit->GetPathName());
	Root->SetBoolField(TEXT("saved"), bSaveAssets);
	return MassBattleUnitMCP::ToJsonString(Root);
}

FString UMassBattleUnitMCPApi::MCP_UnitCreate(const FString& CreateSpecJson, bool bSaveAssets)
{
	TSharedPtr<FJsonObject> Spec = MassBattleUnitMCP::ParseObject(CreateSpecJson);
	FString UnitPath, PackagePath, AssetName;
	if (Spec->TryGetStringField(TEXT("unit_path"), UnitPath))
	{
		const FString Norm = MassBattleUnitMCP::NormalizeObjectPath(UnitPath);
		const FString Pkg = Norm.Left(Norm.Find(TEXT("."), ESearchCase::CaseSensitive, ESearchDir::FromEnd));
		PackagePath = FPackageName::GetLongPackagePath(Pkg);
		AssetName = FPackageName::GetLongPackageAssetName(Pkg);
	}
	else
	{
		PackagePath = Spec->GetStringField(TEXT("package_path"));
		AssetName = Spec->GetStringField(TEXT("asset_name"));
	}
	const FString ObjectPath = PackagePath / AssetName + TEXT(".") + AssetName;

	FString AssetType, TemplatePath;
	Spec->TryGetStringField(TEXT("asset_type"), AssetType);
	Spec->TryGetStringField(TEXT("template_unit"), TemplatePath);
	if (AssetType == TEXT("source_actor"))
	{
		UBlueprint* BP = FKismetEditorUtilities::CreateBlueprint(AMassBattleUnitSource::StaticClass(),
			CreatePackage(*(PackagePath / AssetName)), *AssetName, BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
		FAssetRegistryModule::AssetCreated(BP);
		AMassBattleUnitSource* Source = AMassBattleUnitSource::Resolve(BP);
		if (!TemplatePath.IsEmpty())
		{
			UEngine::FCopyPropertiesForUnrelatedObjectsParams CopyOptions;
			CopyOptions.bDoDelta = false;
			UEngine::CopyPropertiesForUnrelatedObjects(MassBattleUnitMCP::LoadUnit(TemplatePath), Source->UnitData, CopyOptions);
		}
		Spec->TryGetStringField(TEXT("export_path"), Source->ExportPath);
		const TSharedPtr<FJsonObject>* InitData = nullptr;
		if (Spec->TryGetObjectField(TEXT("unit_data"), InitData)) MCP_UnitMergeUpdate(ObjectPath, MassBattleUnitMCP::ToJsonString(*InitData), false);
		FBlueprintEditorUtils::MarkBlueprintAsModified(BP);
		if (bSaveAssets) MassBattleUnitMCP::SaveAsset(BP);
		return MCP_UnitGet(ObjectPath, TEXT("{}"));
	}

	auto* NewUnit = CastChecked<UMassBattleAgentConfigDataAsset>(MassBattleUnitMCP::GetAssetTools().DuplicateAsset(AssetName, PackagePath, MassBattleUnitMCP::LoadUnit(TemplatePath)));
	const TSharedPtr<FJsonObject>* InitData = nullptr;
	if (Spec->TryGetObjectField(TEXT("unit_data"), InitData))
	{
		const TSharedPtr<FJsonObject>* DataObj = nullptr;
		MassBattleUnitMCP::ApplyMergeObject(NewUnit, (*InitData)->TryGetObjectField(TEXT("Data"), DataObj) ? *DataObj : *InitData);
	}
	if (bSaveAssets) MassBattleUnitMCP::SaveAsset(NewUnit);
	auto Root = MassBattleUnitMCP::MakeSuccess();
	Root->SetStringField(TEXT("asset_path"), NewUnit->GetPathName());
	Root->SetBoolField(TEXT("created"), true);
	Root->SetBoolField(TEXT("saved"), bSaveAssets);
	return MassBattleUnitMCP::ToJsonString(Root);
}

FString UMassBattleUnitMCPApi::MCP_UnitList(const FString& OptionsJson)
{
	TSharedPtr<FJsonObject> Options = MassBattleUnitMCP::ParseObject(OptionsJson);
	FString Query;
	Options->TryGetStringField(TEXT("query"), Query);
	Query = Query.ToLower();
	double LimitNum = 200.0;
	Options->TryGetNumberField(TEXT("limit"), LimitNum);
	const int32 Limit = static_cast<int32>(LimitNum);

	TArray<TSharedPtr<FJsonValue>> Units;
	const TArray<FAssetData> Assets = MassBattleUnitMCP::ScanUnitAssets(Options);
	for (const FAssetData& Asset : Assets)
	{
		const FString ObjectPath = Asset.GetObjectPathString();
		if (!Query.IsEmpty() && !ObjectPath.ToLower().Contains(Query)) continue;
		if (Units.Num() >= Limit) break;
		TSharedPtr<FJsonObject> Item = MakeShared<FJsonObject>();
		Item->SetStringField(TEXT("AssetName"), Asset.AssetName.ToString());
		Item->SetStringField(TEXT("ObjectPath"), ObjectPath);
		Item->SetStringField(TEXT("PackagePath"), Asset.PackagePath.ToString());
		Units.Add(MakeShared<FJsonValueObject>(Item));
	}
	auto Root = MassBattleUnitMCP::MakeSuccess();
	Root->SetNumberField(TEXT("count"), Units.Num());
	Root->SetNumberField(TEXT("total_scanned"), Assets.Num());
	Root->SetArrayField(TEXT("units"), Units);
	return MassBattleUnitMCP::ToJsonString(Root);
}

FString UMassBattleUnitMCPApi::MCP_UnitGet(const FString& UnitPath, const FString& OptionsJson)
{
	TSharedPtr<FJsonObject> Options = MassBattleUnitMCP::ParseObject(OptionsJson);
	UMassBattleAgentConfigDataAsset* Unit = MassBattleUnitMCP::LoadUnit(UnitPath);
	AMassBattleUnitSource* Source = Unit->GetTypedOuter<AMassBattleUnitSource>();
	UObject* TargetAsset = Source ? Source->GetSourceAsset() : Unit;

	auto Root = MassBattleUnitMCP::MakeSuccess();
	Root->SetStringField(TEXT("AssetName"), TargetAsset->GetName());
	Root->SetStringField(TEXT("ObjectPath"), TargetAsset->GetPathName());
	Root->SetStringField(TEXT("Class"), TargetAsset->GetClass()->GetPathName());
	if (Source)
	{
		Root->SetStringField(TEXT("export_path"), Source->ExportPath);
		Root->SetStringField(TEXT("exported_unit"), Source->ExportedUnit ? Source->ExportedUnit->GetPathName() : FString());
		Root->SetStringField(TEXT("last_report"), Source->LastReport);
		const FVector Scale = Source->GetRootComponent()->GetRelativeScale3D();
		Root->SetArrayField(TEXT("bp_scale_xyz"), MassBattleUnitMCP::AxesJson(Scale));
		if (Scale.IsUniform()) Root->SetNumberField(TEXT("bp_scale"), Scale.X);
		else Root->SetArrayField(TEXT("bp_scale"), MassBattleUnitMCP::AxesJson(Scale));
	}
	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	for (TFieldIterator<FProperty> It(Unit->GetClass()); It; ++It)
		Data->SetField(It->GetName(), MassBattleUnitMCP::PropertyToJsonValue(*It, It->ContainerPtrToValuePtr<void>(Unit), 6));
	Root->SetObjectField(TEXT("Data"), Data);

	bool bModelSize = false;
	if (Options->TryGetBoolField(TEXT("model_size"), bModelSize) && bModelSize)
	{
		FVector MeshSize = FVector::ZeroVector;
		const FVector Rendered = Source
			? MassBattleUnitMCP::SourceBounds(CastChecked<UBlueprint>(TargetAsset)).GetSize()
			: MassBattleUnitMCP::ModelSize(*Unit, &MeshSize);
		if (Source) MeshSize = Rendered / Source->GetRootComponent()->GetRelativeScale3D().GetAbs();
		Root->SetArrayField(TEXT("mesh_xyz_uu"), MassBattleUnitMCP::AxesJson(MeshSize));
		Root->SetArrayField(TEXT("rendered_xyz_uu"), MassBattleUnitMCP::AxesJson(Rendered));
	}
	return MassBattleUnitMCP::ToJsonString(Root);
}

FString UMassBattleUnitMCPApi::MCP_UnitGetSchema(const FString& OptionsJson)
{
	TSharedPtr<FJsonObject> Options = MassBattleUnitMCP::ParseObject(OptionsJson);
	double DepthNum = 3.0;
	Options->TryGetNumberField(TEXT("depth"), DepthNum);
	TArray<TSharedPtr<FJsonValue>> Fields;
	MassBattleUnitMCP::AddSchemaFields(Fields, UMassBattleAgentConfigDataAsset::StaticClass(), TEXT(""), static_cast<int32>(DepthNum));
	auto Root = MassBattleUnitMCP::MakeSuccess();
	Root->SetStringField(TEXT("asset_class"), UMassBattleAgentConfigDataAsset::StaticClass()->GetPathName());
	Root->SetArrayField(TEXT("fields"), Fields);
	return MassBattleUnitMCP::ToJsonString(Root);
}

FString UMassBattleUnitMCPApi::MCP_UnitExport(const FString& OptionsJson)
{
	TSharedPtr<FJsonObject> Options = MassBattleUnitMCP::ParseObject(OptionsJson);
	FString Format = TEXT("csv"), OutputPath;
	Options->TryGetStringField(TEXT("format"), Format);
	if (!Options->TryGetStringField(TEXT("output_path"), OutputPath))
		OutputPath = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("MassBattleMCP"), TEXT("Exports"),
			FString::Printf(TEXT("massbattle_units_%s.%s"), *FDateTime::UtcNow().ToString(TEXT("%Y%m%d_%H%M%S")), *Format));
	TArray<FString> Fields;
	const TArray<TSharedPtr<FJsonValue>>* FieldsArr = nullptr;
	if (Options->TryGetArrayField(TEXT("fields"), FieldsArr))
		for (const auto& V : *FieldsArr) Fields.Add(V->AsString());
	const TArray<FAssetData> Assets = MassBattleUnitMCP::ScanUnitAssets(Options);
	TArray<FString> CsvLines;
	TArray<FString> Header = { TEXT("AssetName"), TEXT("ObjectPath") };
	Header.Append(Fields);
	CsvLines.Add(FString::Join(Header, TEXT(",")));
	for (const FAssetData& Asset : Assets)
	{
		UObject* Unit = MassBattleUnitMCP::LoadUnit(Asset.GetObjectPathString());
		TArray<FString> Cells = { MassBattleUnitMCP::EscapeCsv(Asset.AssetName.ToString()), MassBattleUnitMCP::EscapeCsv(Asset.GetObjectPathString()) };
		for (const FString& F : Fields)
		{
			void* Ptr = nullptr;
			FProperty* Prop = MassBattleUnitMCP::ResolvePropertyPath(Unit, F, Ptr);
			FString Text;
			Prop->ExportTextItem_Direct(Text, Ptr, nullptr, nullptr, PPF_None);
			Cells.Add(MassBattleUnitMCP::EscapeCsv(Text));
		}
		CsvLines.Add(FString::Join(Cells, TEXT(",")));
	}
	IFileManager::Get().MakeDirectory(*FPaths::GetPath(OutputPath), true);
	FFileHelper::SaveStringToFile(FString::Join(CsvLines, LINE_TERMINATOR), *OutputPath);
	auto Root = MassBattleUnitMCP::MakeSuccess();
	Root->SetStringField(TEXT("format"), Format);
	Root->SetStringField(TEXT("output_path"), OutputPath);
	Root->SetNumberField(TEXT("unit_count"), Assets.Num());
	return MassBattleUnitMCP::ToJsonString(Root);
}

FString UMassBattleUnitMCPApi::MCP_UnitDeleteSoft(const FString& UnitPath, const FString& OptionsJson)
{
	TSharedPtr<FJsonObject> Options = MassBattleUnitMCP::ParseObject(OptionsJson);
	UMassBattleAgentConfigDataAsset* Unit = MassBattleUnitMCP::LoadUnit(UnitPath);
	AMassBattleUnitSource* Source = Unit->GetTypedOuter<AMassBattleUnitSource>();
	UObject* Target = Source ? Source->GetSourceAsset() : Unit;
	FString TrashRoot = TEXT("/Game/_Trash/MassBattle/Units");
	Options->TryGetStringField(TEXT("trash_root"), TrashRoot);
	const FString DestPkg = TrashRoot / FDateTime::UtcNow().ToString(TEXT("%Y-%m-%d"));
	MassBattleUnitMCP::GetAssetTools().RenameAssets({ FAssetRenameData(Target, DestPkg, Target->GetName()) });
	auto Root = MassBattleUnitMCP::MakeSuccess();
	Root->SetStringField(TEXT("trash_path"), DestPkg / Target->GetName() + TEXT(".") + Target->GetName());
	return MassBattleUnitMCP::ToJsonString(Root);
}

FString UMassBattleUnitMCPApi::MCP_UnitDelete(const FString& UnitPath, const FString& OptionsJson)
{
	TSharedPtr<FJsonObject> Options = MassBattleUnitMCP::ParseObject(OptionsJson);
	FString Mode = TEXT("soft");
	Options->TryGetStringField(TEXT("delete_mode"), Mode);
	Options->TryGetStringField(TEXT("mode"), Mode);
	if (Mode == TEXT("soft")) return MCP_UnitDeleteSoft(UnitPath, OptionsJson);
	UMassBattleAgentConfigDataAsset* Unit = MassBattleUnitMCP::LoadUnit(UnitPath);
	AMassBattleUnitSource* Source = Unit->GetTypedOuter<AMassBattleUnitSource>();
	ObjectTools::ForceDeleteObjects({ Source ? Source->GetSourceAsset() : Unit }, false);
	return MassBattleUnitMCP::ToJsonString(MassBattleUnitMCP::MakeSuccess());
}

FString UMassBattleUnitMCPApi::MCP_UnitFindAssets(const FString& QueryJson)
{
	TSharedPtr<FJsonObject> Query = MassBattleUnitMCP::ParseObject(QueryJson);
	FString Text;
	Query->TryGetStringField(TEXT("query"), Text);
	Text = Text.ToLower();
	double LimitNum = 100.0;
	Query->TryGetNumberField(TEXT("limit"), LimitNum);
	const int32 Limit = static_cast<int32>(LimitNum);
	TArray<FName> Roots = MassBattleUnitMCP::ParseRoots(Query);
	TArray<FString> RootStrings;
	for (const FName& R : Roots) RootStrings.Add(R.ToString());
	MassBattleUnitMCP::GetAssetRegistry().ScanPathsSynchronous(RootStrings, true);
	FARFilter Filter;
	Filter.bRecursivePaths = true;
	Filter.bRecursiveClasses = true;
	Filter.PackagePaths = Roots;
	for (UClass* C : { UMassBattleAgentConfigDataAsset::StaticClass(), UStaticMesh::StaticClass(), USkeletalMesh::StaticClass(),
		UNiagaraSystem::StaticClass(), UMassBattleATTDataAsset::StaticClass(), UBlueprint::StaticClass() })
		Filter.ClassPaths.Add(C->GetClassPathName());
	TArray<FAssetData> Assets;
	MassBattleUnitMCP::GetAssetRegistry().GetAssets(Filter, Assets);
	TArray<TSharedPtr<FJsonValue>> Results;
	for (const FAssetData& A : Assets)
	{
		const FString Path = A.GetObjectPathString();
		if (!Text.IsEmpty() && !Path.ToLower().Contains(Text)) continue;
		if (Results.Num() >= Limit) break;
		TSharedPtr<FJsonObject> Item = MakeShared<FJsonObject>();
		Item->SetStringField(TEXT("name"), A.AssetName.ToString());
		Item->SetStringField(TEXT("path"), Path);
		Item->SetStringField(TEXT("class"), A.AssetClassPath.ToString());
		Results.Add(MakeShared<FJsonValueObject>(Item));
	}
	auto Root = MassBattleUnitMCP::MakeSuccess();
	Root->SetNumberField(TEXT("count"), Results.Num());
	Root->SetArrayField(TEXT("assets"), Results);
	return MassBattleUnitMCP::ToJsonString(Root);
}

FString UMassBattleUnitMCPApi::MCP_UnitGetApiStatus()
{
	auto Root = MassBattleUnitMCP::MakeSuccess();
	Root->SetStringField(TEXT("api_name"), TEXT("MassBattleUnitMCPApi"));
	Root->SetStringField(TEXT("module"), TEXT("MassBattleEditorMCP"));
	return MassBattleUnitMCP::ToJsonString(Root);
}
