// Copyright (c) 2025-2026 Winyunq. All rights reserved.

#include "MassBattleUnitEditorMCPApi.h"

#include "MassBattleATTDataAsset.h"
#include "DataAssets/MassBattleAgentConfigDataAsset.h"
#include "Rendering/MassBattleAgentRenderer.h"
#include "AnimPose.h"
#include "Animation/AnimSequence.h"
#include "Animation/Skeleton.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Components/MeshComponent.h"
#include "Components/SceneComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkeletalMeshSocket.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Materials/Material.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceConstant.h"
#include "MaterialEditingLibrary.h"
#include "Math/Float16.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "MeshDescription.h"
#include "Misc/PackageName.h"
#include "NiagaraEmitter.h"
#include "NiagaraMeshRendererProperties.h"
#include "NiagaraSystem.h"
#include "ObjectTools.h"
#include "Rendering/SkeletalMeshModel.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Rendering/SkinWeightVertexBuffer.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "SkeletalMeshAttributes.h"
#include "SkeletalMeshOperations.h"
#include "SkinnedAssetCompiler.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshOperations.h"
#include "StaticMeshResources.h"
#include "StaticToSkeletalMeshConverter.h"
#include "StaticParameterSet.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/SoftObjectPath.h"

namespace MassBattleActorUnitEditorMCP
{
static FString ToJsonString(const TSharedPtr<FJsonObject>& Object)
{
	FString Output;
	TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Output);
	if (Object.IsValid())
	{
		FJsonSerializer::Serialize(Object.ToSharedRef(), Writer);
	}
	return Output;
}

static TSharedPtr<FJsonObject> ParseObject(const FString& Json)
{
	if (Json.TrimStartAndEnd().IsEmpty())
	{
		return MakeShared<FJsonObject>();
	}

	TSharedPtr<FJsonObject> Object;
	TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
	return FJsonSerializer::Deserialize(Reader, Object) && Object.IsValid() ? Object : nullptr;
}

static TSharedPtr<FJsonObject> MakeResult(bool bSuccess)
{
	TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
	Result->SetBoolField(TEXT("success"), bSuccess);
	return Result;
}

static FString MakeError(const FString& Error)
{
	TSharedPtr<FJsonObject> Result = MakeResult(false);
	Result->SetStringField(TEXT("error"), Error);
	return ToJsonString(Result);
}

static void AddIssue(
	TArray<TSharedPtr<FJsonValue>>& Issues,
	const FString& Severity,
	const FString& Code,
	const FString& Message,
	const FString& Field = FString())
{
	TSharedPtr<FJsonObject> Issue = MakeShared<FJsonObject>();
	Issue->SetStringField(TEXT("severity"), Severity);
	Issue->SetStringField(TEXT("code"), Code);
	Issue->SetStringField(TEXT("message"), Message);
	if (!Field.IsEmpty())
	{
		Issue->SetStringField(TEXT("field"), Field);
	}
	Issues.Add(MakeShared<FJsonValueObject>(Issue));
}

static bool HasErrors(const TArray<TSharedPtr<FJsonValue>>& Issues)
{
	for (const TSharedPtr<FJsonValue>& Value : Issues)
	{
		if (!Value.IsValid() || Value->Type != EJson::Object)
		{
			continue;
		}
		FString Severity;
		if (Value->AsObject()->TryGetStringField(TEXT("severity"), Severity)
			&& Severity.Equals(TEXT("error"), ESearchCase::IgnoreCase))
		{
			return true;
		}
	}
	return false;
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
	if (Path.Split(TEXT("/"), &PackagePath, &AssetName, ESearchCase::CaseSensitive, ESearchDir::FromEnd)
		&& !AssetName.IsEmpty())
	{
		return Path + TEXT(".") + AssetName;
	}
	return Path;
}

static bool AssetExistsWithoutLoading(const FString& InPath)
{
	const FString ObjectPath = NormalizeObjectPath(InPath);
	if (ObjectPath.IsEmpty())
	{
		return false;
	}

	if (FindObject<UObject>(nullptr, *ObjectPath))
	{
		return true;
	}

	FAssetRegistryModule& AssetRegistryModule = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
	if (AssetRegistryModule.Get().GetAssetByObjectPath(FSoftObjectPath(ObjectPath)).IsValid())
	{
		return true;
	}

	const FString PackageName = FPackageName::ObjectPathToPackageName(ObjectPath);
	return !PackageName.IsEmpty() && FPackageName::DoesPackageExist(PackageName);
}

template <typename AssetType>
static AssetType* LoadAsset(const FString& Path)
{
	if (Path.TrimStartAndEnd().IsEmpty())
	{
		return nullptr;
	}
	return Cast<AssetType>(FSoftObjectPath(NormalizeObjectPath(Path)).TryLoad());
}

static UClass* LoadActorClass(const FString& ActorPath)
{
	const FString NormalizedPath = NormalizeObjectPath(ActorPath);
	if (NormalizedPath.IsEmpty())
	{
		return nullptr;
	}

	if (UClass* Class = Cast<UClass>(FSoftObjectPath(NormalizedPath).TryLoad()))
	{
		return Class->IsChildOf(AActor::StaticClass()) ? Class : nullptr;
	}

	if (UBlueprint* Blueprint = Cast<UBlueprint>(FSoftObjectPath(NormalizedPath).TryLoad()))
	{
		return Blueprint->GeneratedClass && Blueprint->GeneratedClass->IsChildOf(AActor::StaticClass())
			? Blueprint->GeneratedClass
			: nullptr;
	}

	const FString GeneratedClassPath = NormalizedPath.EndsWith(TEXT("_C"))
		? NormalizedPath
		: NormalizedPath + TEXT("_C");
	UClass* GeneratedClass = Cast<UClass>(FSoftObjectPath(GeneratedClassPath).TryLoad());
	return GeneratedClass && GeneratedClass->IsChildOf(AActor::StaticClass()) ? GeneratedClass : nullptr;
}

static FString GetStringField(const TSharedPtr<FJsonObject>& Object, const FString& Name)
{
	FString Value;
	if (Object.IsValid())
	{
		Object->TryGetStringField(Name, Value);
	}
	return Value;
}

static FString AssetPath(const UObject* Object)
{
	return Object ? Object->GetPathName() : FString();
}

static TSharedPtr<FJsonObject> VectorJson(const FVector& Value)
{
	TSharedPtr<FJsonObject> Object = MakeShared<FJsonObject>();
	Object->SetNumberField(TEXT("x"), Value.X);
	Object->SetNumberField(TEXT("y"), Value.Y);
	Object->SetNumberField(TEXT("z"), Value.Z);
	return Object;
}

static TSharedPtr<FJsonObject> TransformJson(const FTransform& Transform)
{
	TSharedPtr<FJsonObject> Object = MakeShared<FJsonObject>();
	Object->SetObjectField(TEXT("translation"), VectorJson(Transform.GetTranslation()));
	Object->SetObjectField(TEXT("rotation"), VectorJson(Transform.Rotator().Euler()));
	Object->SetObjectField(TEXT("scale"), VectorJson(Transform.GetScale3D()));
	return Object;
}

// Actor sizing is deliberately reported before VAT scaling so batch tools can
// select one shared coefficient without mutating or recentering source assets.
static TSharedPtr<FJsonObject> BodyBoxJson(const FBox& Box)
{
	TSharedPtr<FJsonObject> Object = MakeShared<FJsonObject>();
	Object->SetBoolField(TEXT("valid"), Box.IsValid != 0);
	if (Box.IsValid)
	{
		const FVector Size = Box.GetSize();
		Object->SetObjectField(TEXT("min"), VectorJson(Box.Min));
		Object->SetObjectField(TEXT("max"), VectorJson(Box.Max));
		Object->SetObjectField(TEXT("center"), VectorJson(Box.GetCenter()));
		Object->SetObjectField(TEXT("size"), VectorJson(Size));
		Object->SetNumberField(TEXT("horizontal_max_span_uu"), FMath::Max(Size.X, Size.Y));
		Object->SetNumberField(TEXT("horizontal_min_span_uu"), FMath::Min(Size.X, Size.Y));
		Object->SetNumberField(TEXT("horizontal_area_uu2"), Size.X * Size.Y);
	}
	return Object;
}

static FBox TransformBox(const FBox& Box, const FTransform& Transform)
{
	FBox Result(EForceInit::ForceInit);
	if (!Box.IsValid)
	{
		return Result;
	}

	for (int32 X = 0; X < 2; ++X)
	{
		for (int32 Y = 0; Y < 2; ++Y)
		{
			for (int32 Z = 0; Z < 2; ++Z)
			{
				Result += Transform.TransformPosition(FVector(
					X == 0 ? Box.Min.X : Box.Max.X,
					Y == 0 ? Box.Min.Y : Box.Max.Y,
					Z == 0 ? Box.Min.Z : Box.Max.Z));
			}
		}
	}
	return Result;
}

struct FActorAssemblyContext
{
	AActor* Actor = nullptr;
	bool bOwnsActor = false;
	USkeletalMeshComponent* RootSkeletalComponent = nullptr;
	TArray<USkeletalMeshComponent*> SkeletalComponents;
	TArray<UStaticMeshComponent*> StaticComponents;
	TMap<FString, TSharedPtr<FJsonObject>> OverridesByComponent;
	TArray<TSharedPtr<FJsonValue>> ComponentDescriptions;
	TArray<TSharedPtr<FJsonValue>> Issues;
	FBox EvaluatedBodyBounds = FBox(EForceInit::ForceInit);
	FBox ReferenceBodyBounds = FBox(EForceInit::ForceInit);
	int32 BodyBoundsIncludedComponentCount = 0;
	int32 BodyBoundsExcludedComponentCount = 0;

	~FActorAssemblyContext()
	{
		if (bOwnsActor && IsValid(Actor))
		{
			Actor->Destroy();
		}
	}
};

static UActorComponent* FindComponentByName(AActor* Actor, const FString& ComponentName)
{
	if (!Actor || ComponentName.IsEmpty())
	{
		return nullptr;
	}

	TInlineComponentArray<UActorComponent*> Components(Actor);
	for (UActorComponent* Component : Components)
	{
		if (Component && Component->GetName().Equals(ComponentName, ESearchCase::IgnoreCase))
		{
			return Component;
		}
	}
	return nullptr;
}

static bool ApplyComponentOverrides(const TSharedPtr<FJsonObject>& Spec, FActorAssemblyContext& Context)
{
	const TArray<TSharedPtr<FJsonValue>>* Overrides = nullptr;
	if (!Spec.IsValid() || !Spec->TryGetArrayField(TEXT("component_overrides"), Overrides) || !Overrides)
	{
		return true;
	}

	for (int32 OverrideIndex = 0; OverrideIndex < Overrides->Num(); ++OverrideIndex)
	{
		const TSharedPtr<FJsonValue>& Value = (*Overrides)[OverrideIndex];
		if (!Value.IsValid() || Value->Type != EJson::Object)
		{
			AddIssue(Context.Issues, TEXT("error"), TEXT("invalid_component_override"),
				FString::Printf(TEXT("component_overrides[%d] must be an object."), OverrideIndex),
				TEXT("component_overrides"));
			continue;
		}

		TSharedPtr<FJsonObject> Override = Value->AsObject();
		FString ComponentName = GetStringField(Override, TEXT("component"));
		if (ComponentName.IsEmpty())
		{
			ComponentName = GetStringField(Override, TEXT("component_name"));
		}
		if (ComponentName.IsEmpty())
		{
			AddIssue(Context.Issues, TEXT("error"), TEXT("missing_component_name"),
				FString::Printf(TEXT("component_overrides[%d] is missing component."), OverrideIndex),
				TEXT("component_overrides"));
			continue;
		}

		UActorComponent* Component = FindComponentByName(Context.Actor, ComponentName);
		if (!Component)
		{
			AddIssue(Context.Issues, TEXT("error"), TEXT("actor_component_not_found"),
				FString::Printf(TEXT("Actor component was not found: %s"), *ComponentName),
				TEXT("component_overrides"));
			continue;
		}
		Context.OverridesByComponent.Add(Component->GetName().ToLower(), Override);

		bool bClearMesh = false;
		Override->TryGetBoolField(TEXT("clear_mesh"), bClearMesh);
		if (USkeletalMeshComponent* SkeletalComponent = Cast<USkeletalMeshComponent>(Component))
		{
			if (bClearMesh)
			{
				SkeletalComponent->SetSkeletalMesh(nullptr);
			}
			if (Override->HasField(TEXT("skeletal_mesh")) || Override->HasField(TEXT("mesh")))
			{
				FString MeshPath = GetStringField(Override, TEXT("skeletal_mesh"));
				if (MeshPath.IsEmpty())
				{
					MeshPath = GetStringField(Override, TEXT("mesh"));
				}
				USkeletalMesh* Mesh = MeshPath.IsEmpty() ? nullptr : LoadAsset<USkeletalMesh>(MeshPath);
				if (!MeshPath.IsEmpty() && !Mesh)
				{
					AddIssue(Context.Issues, TEXT("error"), TEXT("skeletal_mesh_not_found"),
						FString::Printf(TEXT("SkeletalMesh override failed to load for %s: %s"), *ComponentName, *MeshPath),
						TEXT("component_overrides"));
				}
				else
				{
					SkeletalComponent->SetSkeletalMesh(Mesh);
				}
			}
		}
		else if (UStaticMeshComponent* StaticComponent = Cast<UStaticMeshComponent>(Component))
		{
			if (bClearMesh)
			{
				StaticComponent->SetStaticMesh(nullptr);
			}
			if (Override->HasField(TEXT("static_mesh")) || Override->HasField(TEXT("mesh")))
			{
				FString MeshPath = GetStringField(Override, TEXT("static_mesh"));
				if (MeshPath.IsEmpty())
				{
					MeshPath = GetStringField(Override, TEXT("mesh"));
				}
				UStaticMesh* Mesh = MeshPath.IsEmpty() ? nullptr : LoadAsset<UStaticMesh>(MeshPath);
				if (!MeshPath.IsEmpty() && !Mesh)
				{
					AddIssue(Context.Issues, TEXT("error"), TEXT("static_mesh_not_found"),
						FString::Printf(TEXT("StaticMesh override failed to load for %s: %s"), *ComponentName, *MeshPath),
						TEXT("component_overrides"));
				}
				else
				{
					StaticComponent->SetStaticMesh(Mesh);
				}
			}
		}
		else if (bClearMesh || Override->HasField(TEXT("skeletal_mesh")) || Override->HasField(TEXT("static_mesh")) || Override->HasField(TEXT("mesh")))
		{
			AddIssue(Context.Issues, TEXT("error"), TEXT("component_is_not_mesh_component"),
				FString::Printf(TEXT("Component %s cannot accept a mesh override."), *ComponentName),
				TEXT("component_overrides"));
		}

		if (USceneComponent* SceneComponent = Cast<USceneComponent>(Component))
		{
			bool bVisible = true;
			if (Override->TryGetBoolField(TEXT("visible"), bVisible))
			{
				SceneComponent->SetVisibility(bVisible, true);
				SceneComponent->SetHiddenInGame(!bVisible, true);
			}
		}

		if (UMeshComponent* MeshComponent = Cast<UMeshComponent>(Component))
		{
			const TArray<TSharedPtr<FJsonValue>>* Materials = nullptr;
			if (Override->TryGetArrayField(TEXT("materials"), Materials) && Materials)
			{
				for (int32 MaterialIndex = 0; MaterialIndex < Materials->Num(); ++MaterialIndex)
				{
					const FString MaterialPath = (*Materials)[MaterialIndex].IsValid() ? (*Materials)[MaterialIndex]->AsString() : FString();
					UMaterialInterface* Material = MaterialPath.IsEmpty() ? nullptr : LoadAsset<UMaterialInterface>(MaterialPath);
					if (!MaterialPath.IsEmpty() && !Material)
					{
						AddIssue(Context.Issues, TEXT("error"), TEXT("material_not_found"),
							FString::Printf(TEXT("Material override failed to load for %s[%d]: %s"), *ComponentName, MaterialIndex, *MaterialPath),
							TEXT("component_overrides"));
						continue;
					}
					MeshComponent->SetMaterial(MaterialIndex, Material);
				}
			}
		}
	}
	return !HasErrors(Context.Issues);
}

static FString ResolveBindBone(const UStaticMeshComponent* StaticComponent, const FActorAssemblyContext& Context)
{
	if (!StaticComponent || !Context.RootSkeletalComponent)
	{
		return FString();
	}

	if (const TSharedPtr<FJsonObject>* Override = Context.OverridesByComponent.Find(StaticComponent->GetName().ToLower()))
	{
		const FString ExplicitBindBone = GetStringField(*Override, TEXT("bind_bone"));
		if (!ExplicitBindBone.IsEmpty())
		{
			return ExplicitBindBone;
		}
	}

	const FName SocketName = StaticComponent->GetAttachSocketName();
	const FName SocketBoneName = SocketName.IsNone()
		? NAME_None
		: Context.RootSkeletalComponent->GetSocketBoneName(SocketName);
	if (!SocketBoneName.IsNone())
	{
		return SocketBoneName.ToString();
	}

	USkeletalMesh* RootMesh = Context.RootSkeletalComponent->GetSkeletalMeshAsset();
	return RootMesh && RootMesh->GetRefSkeleton().GetRawBoneNum() > 0
		? RootMesh->GetRefSkeleton().GetRawRefBoneInfo()[0].Name.ToString()
		: FString();
}

static bool ResolveReferenceBoneToComponent(
	const USkeletalMesh* SkeletalMesh,
	const FName BoneName,
	FTransform& OutBoneToComponent,
	FString& OutError)
{
	if (!SkeletalMesh)
	{
		OutError = TEXT("The parent SkeletalMesh is missing.");
		return false;
	}

	const FReferenceSkeleton& ReferenceSkeleton = SkeletalMesh->GetRefSkeleton();
	const int32 BoneIndex = ReferenceSkeleton.FindBoneIndex(BoneName);
	if (BoneIndex == INDEX_NONE)
	{
		OutError = FString::Printf(TEXT("Reference bone was not found: %s"), *BoneName.ToString());
		return false;
	}

	const TArray<FTransform>& ReferencePose = ReferenceSkeleton.GetRawRefBonePose();
	if (!ReferencePose.IsValidIndex(BoneIndex))
	{
		OutError = FString::Printf(TEXT("Reference pose is missing bone index %d (%s)."), BoneIndex, *BoneName.ToString());
		return false;
	}

	OutBoneToComponent = ReferencePose[BoneIndex];
	int32 ParentIndex = ReferenceSkeleton.GetRawParentIndex(BoneIndex);
	while (ParentIndex != INDEX_NONE)
	{
		if (!ReferencePose.IsValidIndex(ParentIndex))
		{
			OutError = FString::Printf(TEXT("Reference pose is missing parent bone index %d for %s."), ParentIndex, *BoneName.ToString());
			return false;
		}
		OutBoneToComponent *= ReferencePose[ParentIndex];
		ParentIndex = ReferenceSkeleton.GetRawParentIndex(ParentIndex);
	}
	return true;
}

static bool ResolveReferenceSocketToComponent(
	const USceneComponent* ParentComponent,
	const FName SocketName,
	FTransform& OutSocketToComponent,
	FString& OutError)
{
	OutSocketToComponent = FTransform::Identity;
	if (!ParentComponent || SocketName.IsNone())
	{
		return ParentComponent != nullptr;
	}

	if (const USkeletalMeshComponent* SkeletalComponent = Cast<USkeletalMeshComponent>(ParentComponent))
	{
		USkeletalMesh* SkeletalMesh = SkeletalComponent->GetSkeletalMeshAsset();
		if (!SkeletalMesh)
		{
			OutError = FString::Printf(TEXT("Skeletal parent %s has no mesh."), *SkeletalComponent->GetName());
			return false;
		}

		FName BoneName = SocketName;
		FTransform SocketToBone = FTransform::Identity;
		if (const USkeletalMeshSocket* Socket = SkeletalMesh->FindSocket(SocketName))
		{
			BoneName = Socket->BoneName;
			SocketToBone = Socket->GetSocketLocalTransform();
		}

		FTransform BoneToComponent;
		if (!ResolveReferenceBoneToComponent(SkeletalMesh, BoneName, BoneToComponent, OutError))
		{
			OutError = FString::Printf(
				TEXT("Failed to resolve socket %s on %s in the reference pose: %s"),
				*SocketName.ToString(),
				*SkeletalComponent->GetName(),
				*OutError);
			return false;
		}
		OutSocketToComponent = SocketToBone * BoneToComponent;
		return true;
	}

	if (!ParentComponent->DoesSocketExist(SocketName))
	{
		OutError = FString::Printf(TEXT("Socket %s was not found on parent component %s."), *SocketName.ToString(), *ParentComponent->GetName());
		return false;
	}
	OutSocketToComponent = ParentComponent->GetSocketTransform(SocketName, RTS_Component);
	return true;
}

static bool ResolveReferenceComponentToRootRecursive(
	const USceneComponent* Component,
	const USkeletalMeshComponent* RootComponent,
	TSet<const USceneComponent*>& Visiting,
	FTransform& OutComponentToRoot,
	FString& OutError)
{
	if (!Component || !RootComponent)
	{
		OutError = TEXT("Component or root SkeletalMeshComponent is missing.");
		return false;
	}
	if (Component == RootComponent)
	{
		OutComponentToRoot = FTransform::Identity;
		return true;
	}
	if (Visiting.Contains(Component))
	{
		OutError = FString::Printf(TEXT("Attachment cycle detected at component %s."), *Component->GetName());
		return false;
	}
	if (Component->IsUsingAbsoluteLocation() || Component->IsUsingAbsoluteRotation() || Component->IsUsingAbsoluteScale())
	{
		OutError = FString::Printf(
			TEXT("Component %s uses an absolute transform channel; reference-pose Actor assembly requires fully relative attachment transforms."),
			*Component->GetName());
		return false;
	}

	const USceneComponent* ParentComponent = Component->GetAttachParent();
	if (!ParentComponent)
	{
		OutError = FString::Printf(TEXT("Component %s is not attached beneath root component %s."), *Component->GetName(), *RootComponent->GetName());
		return false;
	}

	Visiting.Add(Component);
	FTransform ParentToRoot;
	if (!ResolveReferenceComponentToRootRecursive(ParentComponent, RootComponent, Visiting, ParentToRoot, OutError))
	{
		Visiting.Remove(Component);
		return false;
	}

	FTransform SocketToParent;
	if (!ResolveReferenceSocketToComponent(ParentComponent, Component->GetAttachSocketName(), SocketToParent, OutError))
	{
		Visiting.Remove(Component);
		return false;
	}

	OutComponentToRoot = Component->GetRelativeTransform() * SocketToParent * ParentToRoot;
	Visiting.Remove(Component);
	return true;
}

static bool ResolveReferenceComponentToRoot(
	const USceneComponent* Component,
	const USkeletalMeshComponent* RootComponent,
	FTransform& OutComponentToRoot,
	FString& OutError)
{
	TSet<const USceneComponent*> Visiting;
	return ResolveReferenceComponentToRootRecursive(Component, RootComponent, Visiting, OutComponentToRoot, OutError);
}

static bool IsIncludedAssemblyMesh(const UMeshComponent* MeshComponent, const FActorAssemblyContext& Context)
{
	if (const USkeletalMeshComponent* SkeletalComponent = Cast<USkeletalMeshComponent>(MeshComponent))
	{
		return Context.SkeletalComponents.Contains(const_cast<USkeletalMeshComponent*>(SkeletalComponent));
	}
	if (const UStaticMeshComponent* StaticComponent = Cast<UStaticMeshComponent>(MeshComponent))
	{
		return Context.StaticComponents.Contains(const_cast<UStaticMeshComponent*>(StaticComponent));
	}
	return false;
}

static bool ShouldIncludeInBodyBounds(
	const UMeshComponent* MeshComponent,
	const FActorAssemblyContext& Context,
	FString& OutReason)
{
	if (!IsIncludedAssemblyMesh(MeshComponent, Context))
	{
		OutReason = TEXT("not_in_actor_assembly");
		return false;
	}

	if (const TSharedPtr<FJsonObject>* Override = Context.OverridesByComponent.Find(MeshComponent->GetName().ToLower()))
	{
		bool bIncludeInBodyBounds = true;
		if ((*Override)->TryGetBoolField(TEXT("include_in_body_bounds"), bIncludeInBodyBounds)
			&& !bIncludeInBodyBounds)
		{
			OutReason = TEXT("component_override");
			return false;
		}
	}

	OutReason = TEXT("included_body_mesh");
	return true;
}

static FBox EvaluatedComponentBoundsInRootSpace(
	UMeshComponent* MeshComponent,
	const USkeletalMeshComponent* RootComponent)
{
	if (!MeshComponent || !RootComponent)
	{
		return FBox(EForceInit::ForceInit);
	}

	MeshComponent->UpdateBounds();
	const FBox WorldBounds = MeshComponent->Bounds.GetBox();
	const FTransform WorldToRoot = RootComponent->GetComponentTransform().Inverse();
	return TransformBox(WorldBounds, WorldToRoot);
}

static bool ReferenceComponentBoundsInRootSpace(
	UMeshComponent* MeshComponent,
	const FActorAssemblyContext& Context,
	FBox& OutBounds,
	FString& OutError)
{
	OutBounds = FBox(EForceInit::ForceInit);
	if (!MeshComponent || !Context.RootSkeletalComponent)
	{
		OutError = TEXT("Mesh component or root SkeletalMeshComponent is missing.");
		return false;
	}

	FBox LocalBounds(EForceInit::ForceInit);
	if (const USkeletalMeshComponent* SkeletalComponent = Cast<USkeletalMeshComponent>(MeshComponent))
	{
		const USkeletalMesh* SkeletalMesh = SkeletalComponent->GetSkeletalMeshAsset();
		if (!SkeletalMesh)
		{
			OutError = TEXT("SkeletalMesh is missing.");
			return false;
		}
		LocalBounds = SkeletalMesh->GetImportedBounds().GetBox();
	}
	else if (const UStaticMeshComponent* StaticComponent = Cast<UStaticMeshComponent>(MeshComponent))
	{
		const UStaticMesh* StaticMesh = StaticComponent->GetStaticMesh();
		if (!StaticMesh)
		{
			OutError = TEXT("StaticMesh is missing.");
			return false;
		}
		LocalBounds = StaticMesh->GetBoundingBox();
	}
	else
	{
		OutError = TEXT("Unsupported mesh component class.");
		return false;
	}

	FTransform ComponentToRoot;
	if (!ResolveReferenceComponentToRoot(MeshComponent, Context.RootSkeletalComponent, ComponentToRoot, OutError))
	{
		return false;
	}
	OutBounds = TransformBox(LocalBounds, ComponentToRoot);
	return OutBounds.IsValid != 0;
}

static void DescribeComponents(FActorAssemblyContext& Context)
{
	TInlineComponentArray<UMeshComponent*> MeshComponents(Context.Actor, true);
	MeshComponents.Sort([](const UMeshComponent& A, const UMeshComponent& B)
	{
		return A.GetName() < B.GetName();
	});

	for (UMeshComponent* MeshComponent : MeshComponents)
	{
		TSharedPtr<FJsonObject> Description = MakeShared<FJsonObject>();
		Description->SetStringField(TEXT("component"), MeshComponent->GetName());
		Description->SetStringField(TEXT("component_class"), MeshComponent->GetClass()->GetPathName());
		Description->SetBoolField(TEXT("visible"), MeshComponent->IsVisible());

		FString BodyBoundsReason;
		const bool bIncludeInBodyBounds = ShouldIncludeInBodyBounds(MeshComponent, Context, BodyBoundsReason);
		Description->SetBoolField(TEXT("include_in_body_bounds"), bIncludeInBodyBounds);
		Description->SetStringField(TEXT("body_bounds_reason"), BodyBoundsReason);
		if (IsIncludedAssemblyMesh(MeshComponent, Context))
		{
			if (bIncludeInBodyBounds)
			{
				++Context.BodyBoundsIncludedComponentCount;
			}
			else
			{
				++Context.BodyBoundsExcludedComponentCount;
			}
		}

		if (const USceneComponent* SceneComponent = Cast<USceneComponent>(MeshComponent))
		{
			Description->SetStringField(TEXT("attach_parent"), SceneComponent->GetAttachParent() ? SceneComponent->GetAttachParent()->GetName() : FString());
			Description->SetStringField(TEXT("attach_socket"), SceneComponent->GetAttachSocketName().ToString());
			if (Context.RootSkeletalComponent)
			{
				const FTransform EvaluatedPoseTransform =
					SceneComponent->GetComponentTransform().GetRelativeTransform(Context.RootSkeletalComponent->GetComponentTransform());
				Description->SetObjectField(TEXT("relative_to_root"), TransformJson(EvaluatedPoseTransform));
				Description->SetObjectField(TEXT("evaluated_pose_relative_to_root"), TransformJson(EvaluatedPoseTransform));
				Description->SetObjectField(TEXT("attachment_relative"), TransformJson(SceneComponent->GetRelativeTransform()));
				FTransform ReferencePoseTransform;
				FString ReferencePoseError;
				if (ResolveReferenceComponentToRoot(SceneComponent, Context.RootSkeletalComponent, ReferencePoseTransform, ReferencePoseError))
				{
					Description->SetObjectField(TEXT("reference_pose_relative_to_root"), TransformJson(ReferencePoseTransform));
					Description->SetStringField(TEXT("assembly_transform_space"), TEXT("root_skeleton_reference_pose_model_space"));
				}
				else
				{
					Description->SetStringField(TEXT("reference_pose_transform_error"), ReferencePoseError);
				}
			}
		}

		if (Context.RootSkeletalComponent && IsIncludedAssemblyMesh(MeshComponent, Context))
		{
			if (USkeletalMeshComponent* SkelComp = const_cast<USkeletalMeshComponent*>(Cast<USkeletalMeshComponent>(MeshComponent)))
			{
				const FName MuzzleName = SkelComp->DoesSocketExist(TEXT("MBST_Muzzle")) ? FName(TEXT("MBST_Muzzle")) : FName(TEXT("Muzzle"));
				if (SkelComp->DoesSocketExist(MuzzleName))
				{
					SkelComp->RefreshBoneTransforms();
					const FTransform SocketRelRoot = SkelComp->GetSocketTransform(MuzzleName, RTS_World).GetRelativeTransform(Context.RootSkeletalComponent->GetComponentTransform());
					Description->SetStringField(TEXT("muzzle_socket"), MuzzleName.ToString());
					Description->SetObjectField(TEXT("muzzle_point_root_model"), VectorJson(SocketRelRoot.GetLocation()));
				}
			}
			const FBox EvaluatedBounds = EvaluatedComponentBoundsInRootSpace(MeshComponent, Context.RootSkeletalComponent);
			Description->SetObjectField(TEXT("evaluated_actor_bounds_root_model_space"), BodyBoxJson(EvaluatedBounds));
			if (bIncludeInBodyBounds && EvaluatedBounds.IsValid)
			{
				Context.EvaluatedBodyBounds += EvaluatedBounds;
			}

			FBox ReferenceBounds(EForceInit::ForceInit);
			FString ReferenceBoundsError;
			if (ReferenceComponentBoundsInRootSpace(MeshComponent, Context, ReferenceBounds, ReferenceBoundsError))
			{
				Description->SetObjectField(TEXT("reference_mesh_bounds_root_model_space"), BodyBoxJson(ReferenceBounds));
				if (bIncludeInBodyBounds)
				{
					Context.ReferenceBodyBounds += ReferenceBounds;
				}
			}
			else
			{
				Description->SetStringField(TEXT("reference_mesh_bounds_error"), ReferenceBoundsError);
			}
		}

		if (const USkeletalMeshComponent* SkeletalComponent = Cast<USkeletalMeshComponent>(MeshComponent))
		{
			Description->SetStringField(TEXT("mesh_type"), TEXT("SkeletalMesh"));
			Description->SetStringField(TEXT("mesh"), AssetPath(SkeletalComponent->GetSkeletalMeshAsset()));
			Description->SetBoolField(TEXT("included"), Context.SkeletalComponents.Contains(const_cast<USkeletalMeshComponent*>(SkeletalComponent)));
			Description->SetBoolField(TEXT("root_skeletal_component"), SkeletalComponent == Context.RootSkeletalComponent);
		}
		else if (const UStaticMeshComponent* StaticComponent = Cast<UStaticMeshComponent>(MeshComponent))
		{
			Description->SetStringField(TEXT("mesh_type"), TEXT("StaticMesh"));
			Description->SetStringField(TEXT("mesh"), AssetPath(StaticComponent->GetStaticMesh()));
			Description->SetBoolField(TEXT("included"), Context.StaticComponents.Contains(const_cast<UStaticMeshComponent*>(StaticComponent)));
			Description->SetStringField(TEXT("bind_bone"), ResolveBindBone(StaticComponent, Context));
		}

		TArray<TSharedPtr<FJsonValue>> Materials;
		for (int32 MaterialIndex = 0; MaterialIndex < MeshComponent->GetNumMaterials(); ++MaterialIndex)
		{
			Materials.Add(MakeShared<FJsonValueString>(AssetPath(MeshComponent->GetMaterial(MaterialIndex))));
		}
		Description->SetArrayField(TEXT("materials"), Materials);
		Context.ComponentDescriptions.Add(MakeShared<FJsonValueObject>(Description));
	}
}

static bool SpawnAndInspect(const TSharedPtr<FJsonObject>& Spec, FActorAssemblyContext& Context, AActor* SourceActor = nullptr)
{
	if (SourceActor)
	{
		if (!IsValid(SourceActor) || SourceActor->IsTemplate())
		{
			AddIssue(Context.Issues, TEXT("error"), TEXT("invalid_actor_instance"), TEXT("Select a valid Actor instance."));
			return false;
		}
		Context.Actor = SourceActor;
	}
	else
	{
		FString ActorPath = GetStringField(Spec, TEXT("actor_class"));
		if (ActorPath.IsEmpty())
		{
			ActorPath = GetStringField(Spec, TEXT("actor"));
		}
		if (ActorPath.IsEmpty())
		{
			AddIssue(Context.Issues, TEXT("error"), TEXT("missing_actor_class"), TEXT("actor_class is required."), TEXT("actor_class"));
			return false;
		}

		UClass* ActorClass = LoadActorClass(ActorPath);
		if (!ActorClass)
		{
			AddIssue(Context.Issues, TEXT("error"), TEXT("actor_class_not_found"),
				FString::Printf(TEXT("Actor class or Blueprint could not be loaded: %s"), *ActorPath),
				TEXT("actor_class"));
			return false;
		}
		if (!GEditor)
		{
			AddIssue(Context.Issues, TEXT("error"), TEXT("editor_unavailable"), TEXT("GEditor is unavailable; Actor assembly requires an editor world."));
			return false;
		}

		UWorld* World = GEditor->GetEditorWorldContext().World();
		if (!World)
		{
			AddIssue(Context.Issues, TEXT("error"), TEXT("editor_world_unavailable"), TEXT("The editor world is unavailable; Actor assembly cannot spawn the source Actor."));
			return false;
		}

		FActorSpawnParameters SpawnParameters;
		SpawnParameters.ObjectFlags |= RF_Transient;
		SpawnParameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		SpawnParameters.bHideFromSceneOutliner = true;
		Context.Actor = World->SpawnActor<AActor>(ActorClass, FTransform::Identity, SpawnParameters);
		if (!Context.Actor)
		{
			AddIssue(Context.Issues, TEXT("error"), TEXT("actor_spawn_failed"), FString::Printf(TEXT("Failed to spawn Actor class: %s"), *ActorClass->GetPathName()));
			return false;
		}
		Context.bOwnsActor = true;
	}

	if (Context.bOwnsActor) ApplyComponentOverrides(Spec, Context);
	Context.Actor->UpdateComponentTransforms();

	TInlineComponentArray<USkeletalMeshComponent*> AllSkeletalComponents(Context.Actor, true);
	AllSkeletalComponents.Sort([](const USkeletalMeshComponent& A, const USkeletalMeshComponent& B)
	{
		return A.GetName() < B.GetName();
	});
	for (USkeletalMeshComponent* Component : AllSkeletalComponents)
	{
		if (Component && Component->IsVisible() && Component->GetSkeletalMeshAsset())
		{
			Context.SkeletalComponents.Add(Component);
		}
	}

	FString RequestedRoot = GetStringField(Spec, TEXT("root_component"));
	if (!RequestedRoot.IsEmpty())
	{
		Context.RootSkeletalComponent = Cast<USkeletalMeshComponent>(FindComponentByName(Context.Actor, RequestedRoot));
		if (!Context.RootSkeletalComponent || !Context.RootSkeletalComponent->GetSkeletalMeshAsset())
		{
			AddIssue(Context.Issues, TEXT("error"), TEXT("invalid_root_component"),
				FString::Printf(TEXT("root_component is not a populated SkeletalMeshComponent: %s"), *RequestedRoot),
				TEXT("root_component"));
		}
	}
	if (!Context.RootSkeletalComponent)
	{
		Context.RootSkeletalComponent = Cast<USkeletalMeshComponent>(Context.Actor->GetRootComponent());
		if (Context.RootSkeletalComponent && !Context.RootSkeletalComponent->GetSkeletalMeshAsset())
		{
			Context.RootSkeletalComponent = nullptr;
		}
	}
	if (!Context.RootSkeletalComponent && !Context.SkeletalComponents.IsEmpty())
	{
		Context.RootSkeletalComponent = Context.SkeletalComponents[0];
	}
	if (!Context.RootSkeletalComponent)
	{
		AddIssue(Context.Issues, TEXT("error"), TEXT("missing_root_skeletal_component"), TEXT("The configured Actor has no visible SkeletalMeshComponent with a mesh."));
		DescribeComponents(Context);
		return false;
	}

	Context.SkeletalComponents.Remove(Context.RootSkeletalComponent);
	Context.SkeletalComponents.Insert(Context.RootSkeletalComponent, 0);
	USkeletalMesh* RootMesh = Context.RootSkeletalComponent->GetSkeletalMeshAsset();
	USkeleton* RootSkeleton = RootMesh ? RootMesh->GetSkeleton() : nullptr;
	if (!RootMesh || !RootSkeleton)
	{
		AddIssue(Context.Issues, TEXT("error"), TEXT("root_skeleton_missing"), TEXT("The root SkeletalMesh must reference a Skeleton."));
	}

	for (USkeletalMeshComponent* Component : Context.SkeletalComponents)
	{
		USkeletalMesh* Mesh = Component->GetSkeletalMeshAsset();
		if (Component != Context.RootSkeletalComponent)
		{
			const FTransform RelativeTransform = Component->GetComponentTransform().GetRelativeTransform(Context.RootSkeletalComponent->GetComponentTransform());
			if (!RelativeTransform.Equals(FTransform::Identity, 0.001f))
			{
				AddIssue(Context.Issues, TEXT("error"), TEXT("transformed_modular_skeletal_component"),
					FString::Printf(TEXT("Skeletal component %s has a non-identity transform relative to the root. Modular skeletal parts must share root model space."), *Component->GetName()),
					TEXT("component_overrides"));
			}
		}
		if (RootSkeleton && Mesh && Mesh->GetSkeleton() && !RootSkeleton->IsCompatibleForEditor(Mesh->GetSkeleton()))
		{
			AddIssue(Context.Issues, TEXT("error"), TEXT("incompatible_component_skeleton"),
				FString::Printf(TEXT("Skeletal component %s uses an incompatible Skeleton: %s"), *Component->GetName(), *Mesh->GetSkeleton()->GetPathName()),
				TEXT("component_overrides"));
		}
	}

	TInlineComponentArray<UStaticMeshComponent*> AllStaticComponents(Context.Actor, true);
	AllStaticComponents.Sort([](const UStaticMeshComponent& A, const UStaticMeshComponent& B)
	{
		return A.GetName() < B.GetName();
	});
	for (UStaticMeshComponent* Component : AllStaticComponents)
	{
		if (!Component || !Component->IsVisible() || !Component->GetStaticMesh())
		{
			continue;
		}
		Context.StaticComponents.Add(Component);
		const FString BindBone = ResolveBindBone(Component, Context);
		if (BindBone.IsEmpty() || !RootMesh || RootMesh->GetRefSkeleton().FindBoneIndex(FName(BindBone)) == INDEX_NONE)
		{
			AddIssue(Context.Issues, TEXT("error"), TEXT("static_component_bind_bone_not_found"),
				FString::Printf(TEXT("Static component %s cannot resolve a valid bind bone (resolved '%s')."), *Component->GetName(), *BindBone),
				TEXT("component_overrides"));
		}
		else if (Component->GetAttachSocketName().IsNone()
			&& !Context.OverridesByComponent.Contains(Component->GetName().ToLower()))
		{
			AddIssue(Context.Issues, TEXT("warning"), TEXT("static_component_bound_to_root"),
				FString::Printf(TEXT("Static component %s has no attach socket or explicit bind_bone and will bind to root bone %s."), *Component->GetName(), *BindBone));
		}

		FTransform ReferencePoseTransform;
		FString ReferencePoseError;
		if (!ResolveReferenceComponentToRoot(Component, Context.RootSkeletalComponent, ReferencePoseTransform, ReferencePoseError))
		{
			AddIssue(Context.Issues, TEXT("error"), TEXT("static_component_reference_transform_failed"),
				FString::Printf(TEXT("Static component %s cannot be converted into root reference-pose model space: %s"), *Component->GetName(), *ReferencePoseError),
				TEXT("component_overrides"));
		}
	}

	DescribeComponents(Context);
	return !HasErrors(Context.Issues);
}

static void AddRequiredVatSpecIssues(const TSharedPtr<FJsonObject>& Spec, TArray<TSharedPtr<FJsonValue>>& Issues)
{
	auto RequireString = [&](const FString& Name)
	{
		if (GetStringField(Spec, Name).IsEmpty())
		{
			AddIssue(Issues, TEXT("error"), TEXT("missing_required_field"), Name + TEXT(" is required for strict VAT creation."), Name);
		}
	};
	RequireString(TEXT("unit_name"));
	RequireString(TEXT("target_package_path"));
	RequireString(TEXT("parent_material"));
	RequireString(TEXT("source_renderer_class"));
	RequireString(TEXT("niagara_system"));

	double SampleRate = 0.0;
	if (!Spec.IsValid() || !Spec->TryGetNumberField(TEXT("vat_sample_rate"), SampleRate) || SampleRate <= 0.0)
	{
		AddIssue(Issues, TEXT("error"), TEXT("missing_required_field"), TEXT("vat_sample_rate must be greater than zero."), TEXT("vat_sample_rate"));
	}

	const TSharedPtr<FJsonObject>* Animations = nullptr;
	if (!Spec.IsValid() || !Spec->TryGetObjectField(TEXT("animations"), Animations) || !Animations || !Animations->IsValid() || (*Animations)->Values.IsEmpty())
	{
		AddIssue(Issues, TEXT("error"), TEXT("missing_required_field"), TEXT("animations must contain at least one animation category."), TEXT("animations"));
	}

	if (GetStringField(Spec, TEXT("target_unit")).IsEmpty())
	{
		RequireString(TEXT("template_unit"));
		RequireString(TEXT("target_unit_package_path"));
		double Subtype = 0.0;
		if (!Spec.IsValid() || !Spec->TryGetNumberField(TEXT("subtype"), Subtype))
		{
			AddIssue(Issues, TEXT("error"), TEXT("missing_required_field"), TEXT("subtype is required when target_unit is not supplied."), TEXT("subtype"));
		}
	}
}

static TSharedPtr<FJsonObject> MakeCanonicalSoldierAnimations()
{
	const FString AnimationRoot = TEXT("/Game/Unit/Action/Solider/");
	TSharedPtr<FJsonObject> Animations = MakeShared<FJsonObject>();
	auto SetCategory = [&](const TCHAR* Category, std::initializer_list<const TCHAR*> AssetNames)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		for (const TCHAR* AssetName : AssetNames)
		{
			Values.Add(MakeShared<FJsonValueString>(AnimationRoot + AssetName));
		}
		Animations->SetArrayField(Category, Values);
	};

	SetCategory(TEXT("Idle"), { TEXT("IdleSolider") });
	SetCategory(TEXT("Move"), { TEXT("MoveSolider") });
	SetCategory(TEXT("Appear"), { TEXT("AppearSolider") });
	SetCategory(TEXT("Attack"), { TEXT("AttackSolider") });
	SetCategory(TEXT("Hit"), { TEXT("HitSolider") });
	SetCategory(TEXT("Death"), {
		TEXT("DeathSolider_A"),
		TEXT("DeathSolider_B"),
		TEXT("DeathSolider_C"),
		TEXT("DeathSolider_D"),
		TEXT("DeathSolider_E") });
	return Animations;
}

static int32 CountAnimationEntries(const TSharedPtr<FJsonObject>& Animations)
{
	int32 Count = 0;
	if (!Animations.IsValid())
	{
		return Count;
	}
	for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Animations->Values)
	{
		if (Pair.Value.IsValid() && Pair.Value->Type == EJson::Array)
		{
			Count += Pair.Value->AsArray().Num();
		}
	}
	return Count;
}

static TSharedPtr<FJsonObject> ResolveActorDefaultAnimations(
	const TSharedPtr<FJsonObject>& ResolvedSpec,
	const FActorAssemblyContext& Context,
	TArray<TSharedPtr<FJsonValue>>& Issues)
{
	TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
	const TSharedPtr<FJsonObject>* ExplicitAnimations = nullptr;
	if (ResolvedSpec.IsValid()
		&& ResolvedSpec->TryGetObjectField(TEXT("animations"), ExplicitAnimations)
		&& ExplicitAnimations
		&& ExplicitAnimations->IsValid()
		&& CountAnimationEntries(*ExplicitAnimations) > 0)
	{
		Result->SetStringField(TEXT("source"), TEXT("spec.animations"));
		Result->SetNumberField(TEXT("animation_count"), CountAnimationEntries(*ExplicitAnimations));
		Result->SetBoolField(TEXT("defaulted"), false);
		return Result;
	}

	bool bUseDefaults = true;
	if (ResolvedSpec.IsValid())
	{
		ResolvedSpec->TryGetBoolField(TEXT("use_default_soldier_animations"), bUseDefaults);
	}
	if (!bUseDefaults)
	{
		Result->SetStringField(TEXT("source"), TEXT("disabled"));
		Result->SetNumberField(TEXT("animation_count"), 0);
		Result->SetBoolField(TEXT("defaulted"), false);
		return Result;
	}

	TSharedPtr<FJsonObject> Animations = MakeCanonicalSoldierAnimations();
	ResolvedSpec->SetObjectField(TEXT("animations"), Animations);
	USkeleton* ExpectedSkeleton = nullptr;
	if (Context.RootSkeletalComponent && Context.RootSkeletalComponent->GetSkeletalMeshAsset())
	{
		ExpectedSkeleton = Context.RootSkeletalComponent->GetSkeletalMeshAsset()->GetSkeleton();
	}

	int32 ValidCount = 0;
	TArray<TSharedPtr<FJsonValue>> Assets;
	for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Animations->Values)
	{
		for (const TSharedPtr<FJsonValue>& Value : Pair.Value->AsArray())
		{
			const FString Path = Value->AsString();
			UAnimSequence* Sequence = Cast<UAnimSequence>(FSoftObjectPath(NormalizeObjectPath(Path)).TryLoad());
			const bool bLoadable = Sequence != nullptr;
			const bool bSkeletonMatches = bLoadable && (!ExpectedSkeleton || Sequence->GetSkeleton() == ExpectedSkeleton);
			TSharedPtr<FJsonObject> Asset = MakeShared<FJsonObject>();
			Asset->SetStringField(TEXT("category"), Pair.Key);
			Asset->SetStringField(TEXT("path"), Path);
			Asset->SetBoolField(TEXT("loadable"), bLoadable);
			Asset->SetBoolField(TEXT("skeleton_matches"), bSkeletonMatches);
			Assets.Add(MakeShared<FJsonValueObject>(Asset));
			if (!bLoadable)
			{
				AddIssue(Issues, TEXT("error"), TEXT("default_soldier_animation_missing"),
					FString::Printf(TEXT("Canonical soldier animation is not loadable: %s"), *Path), TEXT("animations"));
			}
			else if (!bSkeletonMatches)
			{
				AddIssue(Issues, TEXT("error"), TEXT("default_soldier_animation_skeleton_mismatch"),
					FString::Printf(TEXT("Canonical soldier animation does not use the Actor root skeleton: %s"), *Path), TEXT("animations"));
			}
			else
			{
				++ValidCount;
			}
		}
	}

	AddIssue(Issues, TEXT("warning"), TEXT("defaulted_canonical_soldier_animations"),
		TEXT("animations was omitted; Actor VAT authoring selected all 10 canonical /Game/Unit/Action/Solider animations (Idle, Move, Appear, Attack, Hit, Death A-E)."),
		TEXT("animations"));
	Result->SetStringField(TEXT("source"), TEXT("canonical_soldier_profile"));
	Result->SetStringField(TEXT("root"), TEXT("/Game/Unit/Action/Solider"));
	Result->SetNumberField(TEXT("animation_count"), CountAnimationEntries(Animations));
	Result->SetNumberField(TEXT("valid_animation_count"), ValidCount);
	Result->SetBoolField(TEXT("defaulted"), true);
	Result->SetArrayField(TEXT("assets"), Assets);
	return Result;
}

static TSharedPtr<FJsonObject> ResolveActorVatSampleRate(
	const TSharedPtr<FJsonObject>& ResolvedSpec,
	TArray<TSharedPtr<FJsonValue>>& Issues)
{
	TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
	double SampleRate = 0.0;
	if (ResolvedSpec.IsValid()
		&& ResolvedSpec->TryGetNumberField(TEXT("vat_sample_rate"), SampleRate)
		&& SampleRate > 0.0)
	{
		Result->SetStringField(TEXT("source"), TEXT("spec.vat_sample_rate"));
		Result->SetNumberField(TEXT("sample_rate"), SampleRate);
		Result->SetBoolField(TEXT("defaulted"), false);
		return Result;
	}

	constexpr double DefaultVatSampleRate = 24.0;
	ResolvedSpec->SetNumberField(TEXT("vat_sample_rate"), DefaultVatSampleRate);
	AddIssue(Issues, TEXT("warning"), TEXT("defaulted_vat_sample_rate"),
		TEXT("vat_sample_rate was omitted; Actor VAT authoring selected the generic 24 Hz default. Projects can override it explicitly."),
		TEXT("vat_sample_rate"));
	Result->SetStringField(TEXT("source"), TEXT("massbattle_mcp_style_default"));
	Result->SetNumberField(TEXT("sample_rate"), DefaultVatSampleRate);
	Result->SetBoolField(TEXT("defaulted"), true);
	return Result;
}

static TSharedPtr<FJsonObject> ResolveActorVatLodDefaults(
	const TSharedPtr<FJsonObject>& ResolvedSpec,
	TArray<TSharedPtr<FJsonValue>>& Issues)
{
	TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
	const TArray<TSharedPtr<FJsonValue>>* ExplicitLods = nullptr;
	if (ResolvedSpec.IsValid()
		&& ResolvedSpec->TryGetArrayField(TEXT("lod_settings"), ExplicitLods)
		&& ExplicitLods
		&& !ExplicitLods->IsEmpty())
	{
		Result->SetStringField(TEXT("source"), TEXT("spec.lod_settings"));
		Result->SetNumberField(TEXT("lod_count"), ExplicitLods->Num());
		Result->SetBoolField(TEXT("defaulted"), false);
		return Result;
	}

	TSharedPtr<FJsonObject> LOD0 = MakeShared<FJsonObject>();
	LOD0->SetNumberField(TEXT("LODIndex"), 0);
	LOD0->SetNumberField(TEXT("ScreenSize"), 0.0);
	LOD0->SetNumberField(TEXT("AnimBlendLevel"), 2);
	LOD0->SetStringField(TEXT("Mode"), TEXT("BoneMode"));
	TArray<TSharedPtr<FJsonValue>> Lods;
	Lods.Add(MakeShared<FJsonValueObject>(LOD0));
	ResolvedSpec->SetArrayField(TEXT("lod_settings"), Lods);
	AddIssue(Issues, TEXT("warning"), TEXT("defaulted_actor_vat_bone_mode"),
		TEXT("lod_settings was omitted; Actor VAT authoring selected LOD0 BoneMode with animation blend level 2."),
		TEXT("lod_settings"));
	Result->SetStringField(TEXT("source"), TEXT("actor_animation_safe_default"));
	Result->SetNumberField(TEXT("lod_count"), 1);
	Result->SetStringField(TEXT("mode"), TEXT("BoneMode"));
	Result->SetNumberField(TEXT("animation_blend_level"), 2);
	Result->SetBoolField(TEXT("defaulted"), true);
	return Result;
}

static bool ResolveAssemblyOutput(
	const TSharedPtr<FJsonObject>& Spec,
	FString& OutPackageName,
	FString& OutAssetName,
	FString& OutObjectPath,
	FString& OutError)
{
	FString ExplicitPath = GetStringField(Spec, TEXT("assembled_skeletal_mesh_path"));
	if (!ExplicitPath.IsEmpty())
	{
		OutObjectPath = NormalizeObjectPath(ExplicitPath);
		OutPackageName = FPackageName::ObjectPathToPackageName(OutObjectPath);
		OutAssetName = FPackageName::ObjectPathToObjectName(OutObjectPath);
	}
	else
	{
		const FString TargetPackagePath = GetStringField(Spec, TEXT("target_package_path"));
		FString UnitName = ObjectTools::SanitizeObjectName(GetStringField(Spec, TEXT("unit_name")));
		OutAssetName = GetStringField(Spec, TEXT("assembled_skeletal_mesh_name"));
		if (OutAssetName.IsEmpty())
		{
			OutAssetName = TEXT("SKM_") + UnitName + TEXT("_Assembled");
		}
		OutAssetName = ObjectTools::SanitizeObjectName(OutAssetName);
		OutPackageName = TargetPackagePath / OutAssetName;
		OutObjectPath = OutPackageName + TEXT(".") + OutAssetName;
	}

	FText PackagePathReason;
	if (OutAssetName.IsEmpty() || !FPackageName::IsValidLongPackageName(OutPackageName, true, &PackagePathReason))
	{
		if (OutError.IsEmpty())
		{
			OutError = PackagePathReason.IsEmpty()
				? TEXT("assembled_skeletal_mesh path is invalid.")
				: PackagePathReason.ToString();
		}
		return false;
	}
	return true;
}

static TSharedPtr<FJsonObject> BuildInspectionResult(const TSharedPtr<FJsonObject>& Spec, FActorAssemblyContext& Context, AActor* SourceActor = nullptr)
{
	const bool bCanAssemble = SpawnAndInspect(Spec, Context, SourceActor);
	TSharedPtr<FJsonObject> Result = MakeResult(true);
	Result->SetStringField(TEXT("inspection_type"), TEXT("actor_unit_assembly"));
	Result->SetStringField(TEXT("actor_class"), Context.Actor ? Context.Actor->GetClass()->GetPathName() : GetStringField(Spec, TEXT("actor_class")));
	Result->SetStringField(TEXT("root_component"), Context.RootSkeletalComponent ? Context.RootSkeletalComponent->GetName() : FString());
	Result->SetNumberField(TEXT("included_skeletal_components"), Context.SkeletalComponents.Num());
	Result->SetNumberField(TEXT("included_static_components"), Context.StaticComponents.Num());
	Result->SetBoolField(TEXT("can_assemble"), bCanAssemble);
	Result->SetArrayField(TEXT("components"), Context.ComponentDescriptions);
	TSharedPtr<FJsonObject> BodyBounds = MakeShared<FJsonObject>();
	BodyBounds->SetStringField(TEXT("policy"), TEXT("traverse_visible_actor_assembly_meshes_excluding_component_overrides"));
	BodyBounds->SetStringField(TEXT("coordinate_space"), TEXT("root_skeleton_model_space_no_recentering"));
	BodyBounds->SetNumberField(TEXT("included_component_count"), Context.BodyBoundsIncludedComponentCount);
	BodyBounds->SetNumberField(TEXT("excluded_component_count"), Context.BodyBoundsExcludedComponentCount);
	BodyBounds->SetObjectField(TEXT("evaluated_actor_pose"), BodyBoxJson(Context.EvaluatedBodyBounds));
	BodyBounds->SetObjectField(TEXT("reference_mesh_pose"), BodyBoxJson(Context.ReferenceBodyBounds));
	Result->SetObjectField(TEXT("body_bounds"), BodyBounds);
	Result->SetArrayField(TEXT("issues"), Context.Issues);
	return Result;
}

static TSharedPtr<FJsonObject> MakeResolvedVatSpec(const TSharedPtr<FJsonObject>& Spec, const FString& AssembledMeshPath)
{
	TSharedPtr<FJsonObject> Resolved = MakeShared<FJsonObject>();
	Resolved->Values = Spec->Values;
	for (const FString& Field : {
		TEXT("actor_class"), TEXT("actor"), TEXT("component_overrides"), TEXT("root_component"),
		TEXT("assembled_skeletal_mesh_name"), TEXT("assembled_skeletal_mesh_path"),
		TEXT("use_default_soldier_animations") })
	{
		Resolved->RemoveField(Field);
	}
	Resolved->SetStringField(TEXT("skeletal_mesh"), AssembledMeshPath);
	return Resolved;
}

static TSharedPtr<FJsonObject> BuildSkinWeightAudit(USkeletalMesh* SkeletalMesh)
{
	TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
	Result->SetBoolField(TEXT("valid"), false);
	if (!SkeletalMesh)
	{
		Result->SetStringField(TEXT("error"), TEXT("SkeletalMesh is null."));
		return Result;
	}

	FSkinnedAssetCompilingManager::Get().FinishCompilation({ SkeletalMesh });
	const FSkeletalMeshRenderData* RenderData = SkeletalMesh->GetResourceForRendering();
	if (!RenderData || RenderData->LODRenderData.IsEmpty())
	{
		Result->SetStringField(TEXT("error"), TEXT("SkeletalMesh has no render LOD data."));
		return Result;
	}

	const FSkeletalMeshLODRenderData& LOD = RenderData->LODRenderData[0];
	const FSkinWeightVertexBuffer* SkinWeights = LOD.GetSkinWeightVertexBuffer();
	if (!SkinWeights || SkinWeights->GetNumVertices() == 0)
	{
		Result->SetStringField(TEXT("error"), TEXT("LOD0 has no readable skin-weight vertices."));
		return Result;
	}

	int32 WeightedVertexCount = 0;
	int32 NonRootWeightedVertexCount = 0;
	int32 MultiInfluenceVertexCount = 0;
	int32 InvalidSectionVertexCount = 0;
	int32 InvalidBoneMapInfluenceCount = 0;
	TSet<int32> UsedMeshBones;
	const uint32 VertexCount = FMath::Min<uint32>(LOD.GetNumVertices(), SkinWeights->GetNumVertices());
	for (uint32 VertexIndex = 0; VertexIndex < VertexCount; ++VertexIndex)
	{
		int32 SectionIndex = INDEX_NONE;
		int32 SectionVertexIndex = INDEX_NONE;
		LOD.GetSectionFromVertexIndex(static_cast<int32>(VertexIndex), SectionIndex, SectionVertexIndex);
		if (!LOD.RenderSections.IsValidIndex(SectionIndex))
		{
			++InvalidSectionVertexCount;
			continue;
		}

		const FSkelMeshRenderSection& Section = LOD.RenderSections[SectionIndex];
		uint32 VertexWeightOffset = 0;
		uint32 VertexInfluenceCount = 0;
		SkinWeights->GetVertexInfluenceOffsetCount(VertexIndex, VertexWeightOffset, VertexInfluenceCount);
		int32 PositiveInfluenceCount = 0;
		bool bHasNonRootInfluence = false;
		for (uint32 InfluenceIndex = 0; InfluenceIndex < VertexInfluenceCount; ++InfluenceIndex)
		{
			if (SkinWeights->GetBoneWeight(VertexIndex, InfluenceIndex) == 0)
			{
				continue;
			}
			++PositiveInfluenceCount;
			const uint32 SectionBoneIndex = SkinWeights->GetBoneIndex(VertexIndex, InfluenceIndex);
			if (!Section.BoneMap.IsValidIndex(static_cast<int32>(SectionBoneIndex)))
			{
				++InvalidBoneMapInfluenceCount;
				continue;
			}
			const int32 MeshBoneIndex = Section.BoneMap[SectionBoneIndex];
			UsedMeshBones.Add(MeshBoneIndex);
			bHasNonRootInfluence |= MeshBoneIndex > 0;
		}
		if (PositiveInfluenceCount > 0)
		{
			++WeightedVertexCount;
		}
		if (PositiveInfluenceCount > 1)
		{
			++MultiInfluenceVertexCount;
		}
		if (bHasNonRootInfluence)
		{
			++NonRootWeightedVertexCount;
		}
	}

	TArray<int32> SortedBoneIndices = UsedMeshBones.Array();
	SortedBoneIndices.Sort();
	TArray<TSharedPtr<FJsonValue>> UsedBones;
	const FReferenceSkeleton& ReferenceSkeleton = SkeletalMesh->GetRefSkeleton();
	for (const int32 BoneIndex : SortedBoneIndices)
	{
		TSharedPtr<FJsonObject> Bone = MakeShared<FJsonObject>();
		Bone->SetNumberField(TEXT("index"), BoneIndex);
		Bone->SetStringField(TEXT("name"), ReferenceSkeleton.IsValidIndex(BoneIndex)
			? ReferenceSkeleton.GetBoneName(BoneIndex).ToString()
			: FString());
		UsedBones.Add(MakeShared<FJsonValueObject>(Bone));
	}

	Result->SetBoolField(TEXT("valid"), InvalidSectionVertexCount == 0 && InvalidBoneMapInfluenceCount == 0);
	Result->SetStringField(TEXT("skeletal_mesh"), SkeletalMesh->GetPathName());
	Result->SetNumberField(TEXT("vertex_count"), VertexCount);
	Result->SetNumberField(TEXT("weighted_vertex_count"), WeightedVertexCount);
	Result->SetNumberField(TEXT("non_root_weighted_vertex_count"), NonRootWeightedVertexCount);
	Result->SetNumberField(TEXT("multi_influence_vertex_count"), MultiInfluenceVertexCount);
	Result->SetNumberField(TEXT("non_root_weighted_vertex_ratio"), VertexCount > 0
		? static_cast<double>(NonRootWeightedVertexCount) / static_cast<double>(VertexCount)
		: 0.0);
	Result->SetNumberField(TEXT("used_mesh_bone_count"), UsedMeshBones.Num());
	Result->SetNumberField(TEXT("invalid_section_vertex_count"), InvalidSectionVertexCount);
	Result->SetNumberField(TEXT("invalid_bone_map_influence_count"), InvalidBoneMapInfluenceCount);
	Result->SetBoolField(TEXT("has_deforming_skin_weights"), NonRootWeightedVertexCount > 0 && UsedMeshBones.Num() > 1);
	Result->SetArrayField(TEXT("used_mesh_bones"), UsedBones);
	return Result;
}

static TSharedPtr<FJsonObject> BoxJson(const FBox& Box)
{
	TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
	Result->SetObjectField(TEXT("min"), VectorJson(Box.Min));
	Result->SetObjectField(TEXT("max"), VectorJson(Box.Max));
	Result->SetObjectField(TEXT("center"), VectorJson(Box.GetCenter()));
	Result->SetObjectField(TEXT("extent"), VectorJson(Box.GetExtent()));
	return Result;
}

static bool ComputeMeshDescriptionBounds(const FMeshDescription& MeshDescription, FBox& OutBounds)
{
	OutBounds = FBox(ForceInit);
	if (MeshDescription.Vertices().Num() == 0)
	{
		return false;
	}

	FStaticMeshConstAttributes Attributes(MeshDescription);
	TVertexAttributesConstRef<FVector3f> Positions = Attributes.GetVertexPositions();
	for (const FVertexID VertexId : MeshDescription.Vertices().GetElementIDs())
	{
		const FVector3f Position = Positions[VertexId];
		OutBounds += FVector(
			static_cast<double>(Position.X),
			static_cast<double>(Position.Y),
			static_cast<double>(Position.Z));
	}
	return OutBounds.IsValid != 0;
}

static TSharedPtr<FJsonObject> BuildCoordinateOriginAudit(USkeletalMesh* SkeletalMesh, UStaticMesh* StaticMesh)
{
	TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
	Result->SetBoolField(TEXT("valid"), false);
	Result->SetStringField(TEXT("coordinate_policy"), TEXT("root_model_space_identity_no_recentering"));
	if (!SkeletalMesh || !StaticMesh)
	{
		Result->SetStringField(TEXT("error"), TEXT("SkeletalMesh or StaticMesh is missing."));
		return Result;
	}

	FMeshDescription SkeletalDescription;
	const FMeshDescription* StaticDescription = StaticMesh->GetMeshDescription(0);
	FBox SkeletalBounds(ForceInit);
	FBox StaticBounds(ForceInit);
	const bool bSkeletalBoundsValid = SkeletalMesh->CloneMeshDescription(0, SkeletalDescription)
		&& ComputeMeshDescriptionBounds(SkeletalDescription, SkeletalBounds);
	const bool bStaticBoundsValid = StaticDescription
		&& ComputeMeshDescriptionBounds(*StaticDescription, StaticBounds);
	if (!bSkeletalBoundsValid || !bStaticBoundsValid)
	{
		Result->SetStringField(TEXT("error"), TEXT("LOD0 MeshDescription bounds are not readable on both meshes."));
		return Result;
	}

	const FVector MinDelta = StaticBounds.Min - SkeletalBounds.Min;
	const FVector MaxDelta = StaticBounds.Max - SkeletalBounds.Max;
	const double MaximumCoordinateDelta = FMath::Max(
		FMath::Max3(FMath::Abs(MinDelta.X), FMath::Abs(MinDelta.Y), FMath::Abs(MinDelta.Z)),
		FMath::Max3(FMath::Abs(MaxDelta.X), FMath::Abs(MaxDelta.Y), FMath::Abs(MaxDelta.Z)));
	constexpr double CoordinateTolerance = 0.01;

	Result->SetBoolField(TEXT("valid"), true);
	Result->SetStringField(TEXT("skeletal_mesh"), SkeletalMesh->GetPathName());
	Result->SetStringField(TEXT("static_mesh"), StaticMesh->GetPathName());
	Result->SetObjectField(TEXT("skeletal_lod0_bounds"), BoxJson(SkeletalBounds));
	Result->SetObjectField(TEXT("static_lod0_bounds"), BoxJson(StaticBounds));
	Result->SetObjectField(TEXT("min_delta"), VectorJson(MinDelta));
	Result->SetObjectField(TEXT("max_delta"), VectorJson(MaxDelta));
	Result->SetNumberField(TEXT("maximum_coordinate_delta"), MaximumCoordinateDelta);
	Result->SetNumberField(TEXT("tolerance"), CoordinateTolerance);
	Result->SetBoolField(TEXT("origin_preserved"), MaximumCoordinateDelta <= CoordinateTolerance);

	const FReferenceSkeleton& ReferenceSkeleton = SkeletalMesh->GetRefSkeleton();
	if (ReferenceSkeleton.GetRawBoneNum() > 0 && !ReferenceSkeleton.GetRawRefBonePose().IsEmpty())
	{
		Result->SetStringField(TEXT("root_bone"), ReferenceSkeleton.GetBoneName(0).ToString());
		Result->SetObjectField(TEXT("root_reference_local_transform"), TransformJson(ReferenceSkeleton.GetRawRefBonePose()[0]));
	}
	return Result;
}

static bool ExpectsContinuousGroundContact(const FString& AnimationName)
{
	const FString LowerName = AnimationName.ToLower();
	if (LowerName.Contains(TEXT("prone"))
		|| LowerName.Contains(TEXT("jump"))
		|| LowerName.Contains(TEXT("death"))
		|| LowerName.Contains(TEXT("roll")))
	{
		return false;
	}
	return LowerName.Contains(TEXT("idle"))
		|| LowerName.Contains(TEXT("shoot"))
		|| LowerName.Contains(TEXT("reload"));
}

static FString RootLockModeName(ERootMotionRootLock::Type Mode)
{
	switch (Mode)
	{
	case ERootMotionRootLock::RefPose:
		return TEXT("RefPose");
	case ERootMotionRootLock::AnimFirstFrame:
		return TEXT("AnimFirstFrame");
	case ERootMotionRootLock::Zero:
		return TEXT("Zero");
	default:
		return TEXT("Unknown");
	}
}

static TSharedPtr<FJsonObject> BuildAnimationGroundingAudit(
	UMassBattleATTDataAsset* DataAsset,
	USkeletalMesh* SkeletalMesh,
	double GroundTolerance)
{
	TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
	Result->SetBoolField(TEXT("valid"), false);
	Result->SetStringField(TEXT("bake_root_policy"), TEXT("SourceAssetSettings"));
	Result->SetStringField(TEXT("legacy_comparison_root_lock_mode"), TEXT("RefPose"));
	Result->SetNumberField(TEXT("ground_tolerance_uu"), GroundTolerance);
	if (!DataAsset || !SkeletalMesh)
	{
		Result->SetStringField(TEXT("error"), TEXT("AnimToTextureDataAsset or SkeletalMesh is missing."));
		return Result;
	}

	const FReferenceSkeleton& ReferenceSkeleton = SkeletalMesh->GetRefSkeleton();
	if (ReferenceSkeleton.GetRawBoneNum() == 0)
	{
		Result->SetStringField(TEXT("error"), TEXT("The SkeletalMesh has no reference bones."));
		return Result;
	}
	const FName RootBone = ReferenceSkeleton.GetBoneName(0);
	TArray<FName> FootBones;
	for (int32 BoneIndex = 0; BoneIndex < ReferenceSkeleton.GetRawBoneNum(); ++BoneIndex)
	{
		const FName BoneName = ReferenceSkeleton.GetBoneName(BoneIndex);
		const FString LowerBoneName = BoneName.ToString().ToLower();
		if (LowerBoneName.Contains(TEXT("foot")) && !LowerBoneName.Contains(TEXT("ik")))
		{
			FootBones.AddUnique(BoneName);
		}
	}
	FootBones.Sort(FNameLexicalLess());

	TArray<TSharedPtr<FJsonValue>> FootBoneValues;
	for (const FName FootBone : FootBones)
	{
		FootBoneValues.Add(MakeShared<FJsonValueString>(FootBone.ToString()));
	}
	Result->SetStringField(TEXT("root_bone"), RootBone.ToString());
	Result->SetArrayField(TEXT("foot_bones"), FootBoneValues);
	if (FootBones.IsEmpty())
	{
		Result->SetStringField(TEXT("error"), TEXT("No non-IK foot bones were found in the reference skeleton."));
		return Result;
	}

	FAnimPoseEvaluationOptions EvaluationOptions;
	EvaluationOptions.EvaluationType = EAnimDataEvalType::Raw;
	EvaluationOptions.bShouldRetarget = true;
	EvaluationOptions.bExtractRootMotion = false;
	// AnimPose scripting maps this to FAnimExtractContext::bIgnoreRootLock.
	// False respects the animation asset's authored root-lock settings, matching
	// the VAT bake. True is used below for an unlocked/raw comparison.
	EvaluationOptions.bIncorporateRootMotionIntoPose = false;
	EvaluationOptions.OptionalSkeletalMesh = SkeletalMesh;
	EvaluationOptions.bEvaluateCurves = false;

	int32 EvaluatedAnimationCount = 0;
	int32 GroundingIssueCount = 0;
	int32 SourceGroundingIssueCount = 0;
	int32 SourceHorizontalDriftIssueCount = 0;
	int32 LegacyRefPoseRootLockIssueCount = 0;
	int32 LegacyRefPoseGroundingIssueCount = 0;
	TArray<TSharedPtr<FJsonValue>> Animations;
	for (int32 AnimationIndex = 0; AnimationIndex < DataAsset->AnimSequences.Num(); ++AnimationIndex)
	{
		const FMassBattleATTAnimSequenceInfo& SequenceInfo = DataAsset->AnimSequences[AnimationIndex];
		UAnimSequence* AnimationSequence = SequenceInfo.AnimSequence;
		if (!SequenceInfo.bEnabled || !AnimationSequence)
		{
			continue;
		}

		const bool bOriginalForceRootLock = AnimationSequence->bForceRootLock;
		const TEnumAsByte<ERootMotionRootLock::Type> OriginalRootMotionRootLock = AnimationSequence->RootMotionRootLock;

		const int32 FrameCount = FMath::Max(1, AnimationSequence->GetNumberOfSampledKeys());
		int32 ValidPoseCount = 0;
		int32 AirborneFrameCount = 0;
		int32 SourceAirborneFrameCount = 0;
		int32 LegacyRefPoseAirborneFrameCount = 0;
		double MinimumContactFootDelta = TNumericLimits<double>::Max();
		double MaximumContactFootDelta = -TNumericLimits<double>::Max();
		double SourceMinimumContactFootDelta = TNumericLimits<double>::Max();
		double SourceMaximumContactFootDelta = -TNumericLimits<double>::Max();
		double LegacyRefPoseMinimumContactFootDelta = TNumericLimits<double>::Max();
		double LegacyRefPoseMaximumContactFootDelta = -TNumericLimits<double>::Max();
		double MaximumRootTranslationDelta = 0.0;
		double SourceMaximumRootTranslationDelta = 0.0;
		double LegacyRefPoseMaximumRootTranslationDelta = 0.0;
		double SourceMaximumHorizontalDriftFromFirst = 0.0;
		double SourceMaximumYawDriftFromFirst = 0.0;
		FVector SourceFirstRootPosition = FVector::ZeroVector;
		double SourceFirstRootYaw = 0.0;
		bool bHasSourceFirstRoot = false;
		int32 WorstAirborneFrame = INDEX_NONE;
		int32 LegacyRefPoseWorstAirborneFrame = INDEX_NONE;
		for (int32 FrameIndex = 0; FrameIndex < FrameCount; ++FrameIndex)
		{
			FAnimPose Pose;
			UAnimPoseExtensions::GetAnimPoseAtFrame(AnimationSequence, FrameIndex, EvaluationOptions, Pose);
			if (!UAnimPoseExtensions::IsValid(Pose))
			{
				continue;
			}
			++ValidPoseCount;

			const FVector RootPosition = UAnimPoseExtensions::GetBonePose(Pose, RootBone, EAnimPoseSpaces::World).GetTranslation();
			const FVector RefRootPosition = UAnimPoseExtensions::GetRefBonePose(Pose, RootBone, EAnimPoseSpaces::World).GetTranslation();
			MaximumRootTranslationDelta = FMath::Max(MaximumRootTranslationDelta, FVector::Distance(RootPosition, RefRootPosition));

			double ContactFootDelta = TNumericLimits<double>::Max();
			for (const FName FootBone : FootBones)
			{
				const double FootZ = UAnimPoseExtensions::GetBonePose(Pose, FootBone, EAnimPoseSpaces::World).GetTranslation().Z;
				const double RefFootZ = UAnimPoseExtensions::GetRefBonePose(Pose, FootBone, EAnimPoseSpaces::World).GetTranslation().Z;
				ContactFootDelta = FMath::Min(ContactFootDelta, FootZ - RefFootZ);
			}
			MinimumContactFootDelta = FMath::Min(MinimumContactFootDelta, ContactFootDelta);
			if (ContactFootDelta > MaximumContactFootDelta)
			{
				MaximumContactFootDelta = ContactFootDelta;
				WorstAirborneFrame = FrameIndex;
			}
			if (ContactFootDelta > GroundTolerance)
			{
				++AirborneFrameCount;
			}

			// Evaluate the same source frame while explicitly ignoring any authored
			// root lock. This exposes raw local root drift for diagnostics without
			// modifying or saving the animation asset.
			EvaluationOptions.bIncorporateRootMotionIntoPose = true;
			FAnimPose SourcePose;
			UAnimPoseExtensions::GetAnimPoseAtFrame(AnimationSequence, FrameIndex, EvaluationOptions, SourcePose);
			EvaluationOptions.bIncorporateRootMotionIntoPose = false;
			if (UAnimPoseExtensions::IsValid(SourcePose))
			{
				const FTransform SourceRootTransform = UAnimPoseExtensions::GetBonePose(SourcePose, RootBone, EAnimPoseSpaces::World);
				const FVector SourceRootPosition = SourceRootTransform.GetTranslation();
				const FVector SourceRefRootPosition = UAnimPoseExtensions::GetRefBonePose(SourcePose, RootBone, EAnimPoseSpaces::World).GetTranslation();
				SourceMaximumRootTranslationDelta = FMath::Max(SourceMaximumRootTranslationDelta, FVector::Distance(SourceRootPosition, SourceRefRootPosition));
				if (!bHasSourceFirstRoot)
				{
					SourceFirstRootPosition = SourceRootPosition;
					SourceFirstRootYaw = SourceRootTransform.Rotator().Yaw;
					bHasSourceFirstRoot = true;
				}
				else
				{
					const FVector RootDeltaFromFirst = SourceRootPosition - SourceFirstRootPosition;
					SourceMaximumHorizontalDriftFromFirst = FMath::Max(
						SourceMaximumHorizontalDriftFromFirst,
						FVector2D(RootDeltaFromFirst.X, RootDeltaFromFirst.Y).Size());
					SourceMaximumYawDriftFromFirst = FMath::Max(
						SourceMaximumYawDriftFromFirst,
						FMath::Abs(FMath::FindDeltaAngleDegrees(SourceFirstRootYaw, SourceRootTransform.Rotator().Yaw)));
				}
				double SourceContactFootDelta = TNumericLimits<double>::Max();
				for (const FName FootBone : FootBones)
				{
					const double FootZ = UAnimPoseExtensions::GetBonePose(SourcePose, FootBone, EAnimPoseSpaces::World).GetTranslation().Z;
					const double RefFootZ = UAnimPoseExtensions::GetRefBonePose(SourcePose, FootBone, EAnimPoseSpaces::World).GetTranslation().Z;
					SourceContactFootDelta = FMath::Min(SourceContactFootDelta, FootZ - RefFootZ);
				}
				SourceMinimumContactFootDelta = FMath::Min(SourceMinimumContactFootDelta, SourceContactFootDelta);
				SourceMaximumContactFootDelta = FMath::Max(SourceMaximumContactFootDelta, SourceContactFootDelta);
				if (SourceContactFootDelta > GroundTolerance)
				{
					++SourceAirborneFrameCount;
				}
			}

			// Retain a diagnostic comparison with the legacy MassBattleFrame bake
			// policy. The settings are restored immediately and are never saved.
			AnimationSequence->bForceRootLock = true;
			AnimationSequence->RootMotionRootLock = ERootMotionRootLock::RefPose;
			FAnimPose LegacyRefPose;
			UAnimPoseExtensions::GetAnimPoseAtFrame(AnimationSequence, FrameIndex, EvaluationOptions, LegacyRefPose);
			AnimationSequence->bForceRootLock = bOriginalForceRootLock;
			AnimationSequence->RootMotionRootLock = OriginalRootMotionRootLock;
			if (UAnimPoseExtensions::IsValid(LegacyRefPose))
			{
				const FVector LegacyRootPosition = UAnimPoseExtensions::GetBonePose(LegacyRefPose, RootBone, EAnimPoseSpaces::World).GetTranslation();
				const FVector LegacyRefRootPosition = UAnimPoseExtensions::GetRefBonePose(LegacyRefPose, RootBone, EAnimPoseSpaces::World).GetTranslation();
				LegacyRefPoseMaximumRootTranslationDelta = FMath::Max(
					LegacyRefPoseMaximumRootTranslationDelta,
					FVector::Distance(LegacyRootPosition, LegacyRefRootPosition));

				double LegacyContactFootDelta = TNumericLimits<double>::Max();
				for (const FName FootBone : FootBones)
				{
					const double FootZ = UAnimPoseExtensions::GetBonePose(LegacyRefPose, FootBone, EAnimPoseSpaces::World).GetTranslation().Z;
					const double RefFootZ = UAnimPoseExtensions::GetRefBonePose(LegacyRefPose, FootBone, EAnimPoseSpaces::World).GetTranslation().Z;
					LegacyContactFootDelta = FMath::Min(LegacyContactFootDelta, FootZ - RefFootZ);
				}
				LegacyRefPoseMinimumContactFootDelta = FMath::Min(LegacyRefPoseMinimumContactFootDelta, LegacyContactFootDelta);
				if (LegacyContactFootDelta > LegacyRefPoseMaximumContactFootDelta)
				{
					LegacyRefPoseMaximumContactFootDelta = LegacyContactFootDelta;
					LegacyRefPoseWorstAirborneFrame = FrameIndex;
				}
				if (LegacyContactFootDelta > GroundTolerance)
				{
					++LegacyRefPoseAirborneFrameCount;
				}
			}
		}

		AnimationSequence->bForceRootLock = bOriginalForceRootLock;
		AnimationSequence->RootMotionRootLock = OriginalRootMotionRootLock;

		const bool bLegacyRefPoseRootLockValid = LegacyRefPoseMaximumRootTranslationDelta <= 0.1;
		const bool bExpectedGroundContact = ExpectsContinuousGroundContact(AnimationSequence->GetName());
		const bool bLikelyGroundingIssue = bExpectedGroundContact
			&& AirborneFrameCount > 0
			&& MaximumContactFootDelta > GroundTolerance;
		const bool bSourceLikelyGroundingIssue = bExpectedGroundContact
			&& SourceAirborneFrameCount > 0
			&& SourceMaximumContactFootDelta > GroundTolerance;
		const bool bLegacyRefPoseLikelyGroundingIssue = bExpectedGroundContact
			&& LegacyRefPoseAirborneFrameCount > 0
			&& LegacyRefPoseMaximumContactFootDelta > GroundTolerance;
		const bool bSourceHorizontalDriftIssue = SourceMaximumHorizontalDriftFromFirst > 1.0
			|| SourceMaximumYawDriftFromFirst > 1.0;
		GroundingIssueCount += bLikelyGroundingIssue ? 1 : 0;
		SourceGroundingIssueCount += bSourceLikelyGroundingIssue ? 1 : 0;
		SourceHorizontalDriftIssueCount += bSourceHorizontalDriftIssue ? 1 : 0;
		LegacyRefPoseRootLockIssueCount += bLegacyRefPoseRootLockValid ? 0 : 1;
		LegacyRefPoseGroundingIssueCount += bLegacyRefPoseLikelyGroundingIssue ? 1 : 0;
		++EvaluatedAnimationCount;

		TSharedPtr<FJsonObject> Animation = MakeShared<FJsonObject>();
		Animation->SetNumberField(TEXT("index"), AnimationIndex);
		Animation->SetStringField(TEXT("path"), AnimationSequence->GetPathName());
		Animation->SetNumberField(TEXT("sampled_frame_count"), FrameCount);
		Animation->SetNumberField(TEXT("valid_pose_count"), ValidPoseCount);
		Animation->SetBoolField(TEXT("ground_contact_expected"), bExpectedGroundContact);
		Animation->SetBoolField(TEXT("source_asset_force_root_lock"), bOriginalForceRootLock);
		Animation->SetStringField(TEXT("source_asset_root_lock_mode"), RootLockModeName(OriginalRootMotionRootLock));
		Animation->SetNumberField(TEXT("maximum_root_translation_delta"), MaximumRootTranslationDelta);
		Animation->SetNumberField(TEXT("airborne_frame_count"), AirborneFrameCount);
		Animation->SetNumberField(TEXT("airborne_frame_ratio"), ValidPoseCount > 0
			? static_cast<double>(AirborneFrameCount) / static_cast<double>(ValidPoseCount)
			: 0.0);
		Animation->SetNumberField(TEXT("minimum_contact_foot_delta"), FMath::IsFinite(MinimumContactFootDelta) ? MinimumContactFootDelta : 0.0);
		Animation->SetNumberField(TEXT("maximum_contact_foot_delta"), FMath::IsFinite(MaximumContactFootDelta) ? MaximumContactFootDelta : 0.0);
		Animation->SetNumberField(TEXT("worst_airborne_frame"), WorstAirborneFrame);
		Animation->SetBoolField(TEXT("likely_grounding_issue"), bLikelyGroundingIssue);
		Animation->SetNumberField(TEXT("source_maximum_root_translation_delta"), SourceMaximumRootTranslationDelta);
		Animation->SetNumberField(TEXT("source_maximum_horizontal_drift_from_first"), SourceMaximumHorizontalDriftFromFirst);
		Animation->SetNumberField(TEXT("source_maximum_yaw_drift_from_first"), SourceMaximumYawDriftFromFirst);
		Animation->SetBoolField(TEXT("source_horizontal_drift_issue"), bSourceHorizontalDriftIssue);
		Animation->SetNumberField(TEXT("source_airborne_frame_count"), SourceAirborneFrameCount);
		Animation->SetNumberField(TEXT("source_minimum_contact_foot_delta"), FMath::IsFinite(SourceMinimumContactFootDelta) ? SourceMinimumContactFootDelta : 0.0);
		Animation->SetNumberField(TEXT("source_maximum_contact_foot_delta"), FMath::IsFinite(SourceMaximumContactFootDelta) ? SourceMaximumContactFootDelta : 0.0);
		Animation->SetBoolField(TEXT("source_likely_grounding_issue"), bSourceLikelyGroundingIssue);
		Animation->SetBoolField(TEXT("legacy_refpose_root_lock_valid"), bLegacyRefPoseRootLockValid);
		Animation->SetNumberField(TEXT("legacy_refpose_maximum_root_translation_delta"), LegacyRefPoseMaximumRootTranslationDelta);
		Animation->SetNumberField(TEXT("legacy_refpose_airborne_frame_count"), LegacyRefPoseAirborneFrameCount);
		Animation->SetNumberField(TEXT("legacy_refpose_minimum_contact_foot_delta"), FMath::IsFinite(LegacyRefPoseMinimumContactFootDelta) ? LegacyRefPoseMinimumContactFootDelta : 0.0);
		Animation->SetNumberField(TEXT("legacy_refpose_maximum_contact_foot_delta"), FMath::IsFinite(LegacyRefPoseMaximumContactFootDelta) ? LegacyRefPoseMaximumContactFootDelta : 0.0);
		Animation->SetNumberField(TEXT("legacy_refpose_worst_airborne_frame"), LegacyRefPoseWorstAirborneFrame);
		Animation->SetBoolField(TEXT("legacy_refpose_likely_grounding_issue"), bLegacyRefPoseLikelyGroundingIssue);
		Animations.Add(MakeShared<FJsonValueObject>(Animation));
	}

	Result->SetBoolField(TEXT("valid"), EvaluatedAnimationCount > 0);
	Result->SetNumberField(TEXT("evaluated_animation_count"), EvaluatedAnimationCount);
	Result->SetNumberField(TEXT("likely_grounding_issue_count"), GroundingIssueCount);
	Result->SetNumberField(TEXT("source_likely_grounding_issue_count"), SourceGroundingIssueCount);
	Result->SetNumberField(TEXT("source_horizontal_drift_issue_count"), SourceHorizontalDriftIssueCount);
	Result->SetNumberField(TEXT("legacy_refpose_root_lock_issue_count"), LegacyRefPoseRootLockIssueCount);
	Result->SetNumberField(TEXT("legacy_refpose_likely_grounding_issue_count"), LegacyRefPoseGroundingIssueCount);
	Result->SetArrayField(TEXT("animations"), Animations);
	return Result;
}

static int32 CountChangedFramePairs(
	const TArray64<uint8>& MipData,
	int64 FrameByteCount,
	int32 StartFrame,
	int32 EndFrame)
{
	if (FrameByteCount <= 0 || StartFrame < 0 || EndFrame <= StartFrame)
	{
		return 0;
	}
	int32 ChangedPairs = 0;
	for (int32 Frame = StartFrame + 1; Frame <= EndFrame; ++Frame)
	{
		const int64 PreviousOffset = static_cast<int64>(Frame - 1) * FrameByteCount;
		const int64 CurrentOffset = static_cast<int64>(Frame) * FrameByteCount;
		if (CurrentOffset + FrameByteCount > MipData.Num())
		{
			break;
		}
		if (FMemory::Memcmp(MipData.GetData() + PreviousOffset, MipData.GetData() + CurrentOffset, FrameByteCount) != 0)
		{
			++ChangedPairs;
		}
	}
	return ChangedPairs;
}

static TSharedPtr<FJsonObject> BuildVertexMotionAudit(UMassBattleATTDataAsset* DataAsset)
{
	TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
	Result->SetBoolField(TEXT("valid"), false);
	if (!DataAsset)
	{
		Result->SetStringField(TEXT("error"), TEXT("AnimToTextureDataAsset is null."));
		return Result;
	}

	const bool bBoneMode = DataAsset->Mode == EMassBattleATTMode::Bone;
	UTexture2D* PositionTexture = bBoneMode
		? DataAsset->BonePositionTexture.LoadSynchronous()
		: DataAsset->VertexPositionTexture.LoadSynchronous();
	if (!PositionTexture || !PositionTexture->Source.IsValid())
	{
		Result->SetStringField(TEXT("error"), bBoneMode
			? TEXT("Bone position texture has no readable source mip.")
			: TEXT("Vertex position texture has no readable source mip."));
		return Result;
	}

	TArray64<uint8> MipData;
	if (!PositionTexture->Source.GetMipData(MipData, 0))
	{
		Result->SetStringField(TEXT("error"), bBoneMode
			? TEXT("Failed to read bone position texture mip 0.")
			: TEXT("Failed to read vertex position texture mip 0."));
		return Result;
	}

	const int64 Width = PositionTexture->Source.GetSizeX();
	const int64 Height = PositionTexture->Source.GetSizeY();
	const int64 BytesPerPixel = PositionTexture->Source.GetBytesPerPixel();
	const int32 RowsPerFrame = bBoneMode ? DataAsset->BoneRowsPerFrame : DataAsset->VertexRowsPerFrame;
	const int32 FrameOffset = bBoneMode ? 1 : 0;
	const int32 DeclaredTextureFrameCount = DataAsset->NumFrames + FrameOffset;
	const int64 FrameByteCount = Width * FMath::Max(1, RowsPerFrame) * BytesPerPixel;
	const int32 AvailableFrameCount = FrameByteCount > 0
		? FMath::Min<int32>(DeclaredTextureFrameCount, static_cast<int32>(MipData.Num() / FrameByteCount))
		: 0;
	const int32 ChangedFramePairs = CountChangedFramePairs(
		MipData,
		FrameByteCount,
		FrameOffset,
		FMath::Min(FrameOffset + DataAsset->NumFrames - 1, AvailableFrameCount - 1));

	TArray<TSharedPtr<FJsonValue>> AnimationAudits;
	for (int32 Index = 0; Index < DataAsset->Animations.Num(); ++Index)
	{
		const FMassBattleATTAnimInfo& AnimInfo = DataAsset->Animations[Index];
		TSharedPtr<FJsonObject> Animation = MakeShared<FJsonObject>();
		Animation->SetNumberField(TEXT("index"), Index);
		if (DataAsset->AnimSequences.IsValidIndex(Index) && DataAsset->AnimSequences[Index].AnimSequence)
		{
			Animation->SetStringField(TEXT("animation"), DataAsset->AnimSequences[Index].AnimSequence->GetPathName());
		}
		Animation->SetNumberField(TEXT("start_frame"), AnimInfo.StartFrame);
		Animation->SetNumberField(TEXT("end_frame"), AnimInfo.EndFrame);
		const int32 AnimationChangedPairs = CountChangedFramePairs(
			MipData,
			FrameByteCount,
			FrameOffset + AnimInfo.StartFrame,
			FMath::Min(FrameOffset + AnimInfo.EndFrame, AvailableFrameCount - 1));
		Animation->SetNumberField(TEXT("changed_frame_pairs"), AnimationChangedPairs);
		Animation->SetBoolField(TEXT("has_motion"), AnimationChangedPairs > 0);
		Animation->SetBoolField(bBoneMode ? TEXT("has_bone_motion") : TEXT("has_vertex_motion"), AnimationChangedPairs > 0);
		AnimationAudits.Add(MakeShared<FJsonValueObject>(Animation));
	}

	Result->SetBoolField(TEXT("valid"), AvailableFrameCount == DeclaredTextureFrameCount && DataAsset->NumFrames > 0);
	Result->SetStringField(TEXT("motion_domain"), bBoneMode ? TEXT("bone") : TEXT("vertex"));
	Result->SetStringField(TEXT("position_texture"), PositionTexture->GetPathName());
	Result->SetNumberField(TEXT("width"), Width);
	Result->SetNumberField(TEXT("height"), Height);
	Result->SetNumberField(TEXT("bytes_per_pixel"), BytesPerPixel);
	Result->SetNumberField(TEXT("source_mip_bytes"), MipData.Num());
	Result->SetNumberField(TEXT("rows_per_frame"), RowsPerFrame);
	Result->SetNumberField(TEXT("frame_offset"), FrameOffset);
	Result->SetNumberField(TEXT("declared_frame_count"), DataAsset->NumFrames);
	Result->SetNumberField(TEXT("declared_texture_frame_count"), DeclaredTextureFrameCount);
	Result->SetNumberField(TEXT("available_frame_count"), AvailableFrameCount);
	Result->SetNumberField(TEXT("changed_frame_pairs"), ChangedFramePairs);
	Result->SetBoolField(TEXT("has_motion"), ChangedFramePairs > 0);
	Result->SetBoolField(bBoneMode ? TEXT("has_bone_motion") : TEXT("has_vertex_motion"), ChangedFramePairs > 0);
	Result->SetArrayField(TEXT("animations"), AnimationAudits);
	return Result;
}

static TSharedPtr<FJsonObject> BuildVatUvAudit(UStaticMesh* StaticMesh, int32 LODIndex, int32 UVChannel)
{
	TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
	Result->SetBoolField(TEXT("valid"), false);
	if (!StaticMesh || !StaticMesh->GetRenderData() || !StaticMesh->GetRenderData()->LODResources.IsValidIndex(LODIndex))
	{
		Result->SetStringField(TEXT("error"), TEXT("StaticMesh VAT LOD is not readable."));
		return Result;
	}

	const FStaticMeshLODResources& LOD = StaticMesh->GetRenderData()->LODResources[LODIndex];
	const FStaticMeshVertexBuffer& Vertices = LOD.VertexBuffers.StaticMeshVertexBuffer;
	const int32 TexCoordCount = Vertices.GetNumTexCoords();
	const uint32 VertexCount = Vertices.GetNumVertices();
	Result->SetStringField(TEXT("static_mesh"), StaticMesh->GetPathName());
	Result->SetNumberField(TEXT("lod_index"), LODIndex);
	Result->SetNumberField(TEXT("uv_channel"), UVChannel);
	Result->SetNumberField(TEXT("tex_coord_count"), TexCoordCount);
	Result->SetNumberField(TEXT("vertex_count"), VertexCount);
	if (UVChannel < 0 || UVChannel >= TexCoordCount || VertexCount == 0)
	{
		Result->SetStringField(TEXT("error"), TEXT("Configured VAT UV channel is missing from the StaticMesh LOD."));
		return Result;
	}

	FVector2f MinUV(FLT_MAX, FLT_MAX);
	FVector2f MaxUV(-FLT_MAX, -FLT_MAX);
	int32 NonFiniteCount = 0;
	for (uint32 VertexIndex = 0; VertexIndex < VertexCount; ++VertexIndex)
	{
		const FVector2f UV = Vertices.GetVertexUV(VertexIndex, UVChannel);
		if (!FMath::IsFinite(UV.X) || !FMath::IsFinite(UV.Y))
		{
			++NonFiniteCount;
			continue;
		}
		MinUV.X = FMath::Min(MinUV.X, UV.X);
		MinUV.Y = FMath::Min(MinUV.Y, UV.Y);
		MaxUV.X = FMath::Max(MaxUV.X, UV.X);
		MaxUV.Y = FMath::Max(MaxUV.Y, UV.Y);
	}
	const bool bHasVariation = MaxUV.X > MinUV.X || MaxUV.Y > MinUV.Y;
	Result->SetBoolField(TEXT("valid"), NonFiniteCount == 0 && bHasVariation);
	Result->SetNumberField(TEXT("non_finite_uv_count"), NonFiniteCount);
	Result->SetNumberField(TEXT("min_u"), MinUV.X);
	Result->SetNumberField(TEXT("min_v"), MinUV.Y);
	Result->SetNumberField(TEXT("max_u"), MaxUV.X);
	Result->SetNumberField(TEXT("max_v"), MaxUV.Y);
	Result->SetBoolField(TEXT("has_uv_variation"), bHasVariation);
	return Result;
}

static TSharedPtr<FJsonObject> BuildMaterialParameterAssociationAudit(
	UMaterialInstanceConstant* MaterialInstance,
	EMaterialParameterAssociation Association)
{
	TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
	TSharedPtr<FJsonObject> Switches = MakeShared<FJsonObject>();
	for (const FName Name : {
		FName(TEXT("BoneMode")), FName(TEXT("UseVAT")), FName(TEXT("LegacyAnimData")),
		FName(TEXT("AutoPlay")), FName(TEXT("UseUV0")), FName(TEXT("UseUV1")),
		FName(TEXT("UseUV2")), FName(TEXT("UseUV3")), FName(TEXT("UseTwoInfluences")),
		FName(TEXT("UseFourInfluences")), FName(TEXT("UseBlend2")), FName(TEXT("UseBlend3")),
		FName(TEXT("UseColorTex")), FName(TEXT("UseNormalTex")), FName(TEXT("UseRoughnessTex")),
		FName(TEXT("UseMetallicTex")), FName(TEXT("UseSpecularTex")), FName(TEXT("UseARMTex")) })
	{
		Switches->SetBoolField(Name.ToString(), UMaterialEditingLibrary::GetMaterialInstanceStaticSwitchParameterValue(
			MaterialInstance, Name, Association));
	}

	TSharedPtr<FJsonObject> Textures = MakeShared<FJsonObject>();
	for (const FName Name : {
		FName(TEXT("PositionTexture")), FName(TEXT("NormalTexture")),
		FName(TEXT("BonePositionTexture")), FName(TEXT("BoneRotationTexture")),
		FName(TEXT("BoneWeightsTexture")), FName(TEXT("AnimDataTex")),
		FName(TEXT("BaseColorTex")), FName(TEXT("NormalTex")), FName(TEXT("RoughnessTex")),
		FName(TEXT("MetallicTex")), FName(TEXT("SpecularTex")), FName(TEXT("ARMTex")) })
	{
		UTexture* Texture = UMaterialEditingLibrary::GetMaterialInstanceTextureParameterValue(MaterialInstance, Name, Association);
		Textures->SetStringField(Name.ToString(), Texture ? Texture->GetPathName() : FString());
	}

	TSharedPtr<FJsonObject> Scalars = MakeShared<FJsonObject>();
	for (const FName Name : {
		FName(TEXT("RowsPerFrame")), FName(TEXT("BoneWeightsRowsPerFrame")),
		FName(TEXT("NumBones")), FName(TEXT("NumFrames")), FName(TEXT("SampleRate")) })
	{
		Scalars->SetNumberField(Name.ToString(), UMaterialEditingLibrary::GetMaterialInstanceScalarParameterValue(
			MaterialInstance, Name, Association));
	}
	Result->SetObjectField(TEXT("switches"), Switches);
	Result->SetObjectField(TEXT("textures"), Textures);
	Result->SetObjectField(TEXT("scalars"), Scalars);
	return Result;
}

static bool MaterialHasTextureValue(UMaterialInstanceConstant* Instance, const FName Name, UTexture* Expected)
{
	if (!Instance || !Expected)
	{
		return false;
	}
	return UMaterialEditingLibrary::GetMaterialInstanceTextureParameterValue(
		Instance, Name, EMaterialParameterAssociation::GlobalParameter) == Expected
		|| UMaterialEditingLibrary::GetMaterialInstanceTextureParameterValue(
			Instance, Name, EMaterialParameterAssociation::LayerParameter) == Expected;
}

// The bake writes one texture set per LOD and keeps only the last set on the data asset.
static UTexture* LoadVatTextureForLOD(const TSoftObjectPtr<UTexture2D>& Texture, int32 BakedLOD, int32 LOD)
{
	const FString BakedSuffix = FString::Printf(TEXT("_LOD%d"), BakedLOD);
	const FString AssetName = Texture.ToSoftObjectPath().GetAssetName();
	if (LOD == BakedLOD || !AssetName.EndsWith(BakedSuffix, ESearchCase::CaseSensitive))
	{
		return Texture.LoadSynchronous();
	}

	const FString LodAssetName = AssetName.LeftChop(BakedSuffix.Len()) + FString::Printf(TEXT("_LOD%d"), LOD);
	const FString Folder = FPackageName::GetLongPackagePath(Texture.ToSoftObjectPath().GetLongPackageName());
	return Cast<UTexture2D>(FSoftObjectPath(Folder / LodAssetName + TEXT(".") + LodAssetName).TryLoad());
}

static bool MaterialHasScalarValue(UMaterialInstanceConstant* Instance, const FName Name, float Expected)
{
	if (!Instance)
	{
		return false;
	}
	const float GlobalValue = UMaterialEditingLibrary::GetMaterialInstanceScalarParameterValue(
		Instance, Name, EMaterialParameterAssociation::GlobalParameter);
	const float LayerValue = UMaterialEditingLibrary::GetMaterialInstanceScalarParameterValue(
		Instance, Name, EMaterialParameterAssociation::LayerParameter);
	return FMath::IsNearlyEqual(GlobalValue, Expected) || FMath::IsNearlyEqual(LayerValue, Expected);
}

static bool MaterialHasVectorValue(UMaterialInstanceConstant* Instance, const FName Name, const FVector3f& Expected)
{
	if (!Instance)
	{
		return false;
	}
	auto Matches = [&Expected](const FLinearColor& Actual)
	{
		return FMath::IsNearlyEqual(Actual.R, Expected.X, 0.5f)
			&& FMath::IsNearlyEqual(Actual.G, Expected.Y, 0.5f)
			&& FMath::IsNearlyEqual(Actual.B, Expected.Z, 0.5f);
	};
	const FLinearColor GlobalValue = UMaterialEditingLibrary::GetMaterialInstanceVectorParameterValue(
		Instance, Name, EMaterialParameterAssociation::GlobalParameter);
	const FLinearColor LayerValue = UMaterialEditingLibrary::GetMaterialInstanceVectorParameterValue(
		Instance, Name, EMaterialParameterAssociation::LayerParameter);
	return Matches(GlobalValue) || Matches(LayerValue);
}

static TArray<FString> GetSourceMaterialTexturePaths(UMaterialInterface* Material)
{
	TSet<FString> Paths;
	if (!Material)
	{
		return {};
	}

	#if ENGINE_MAJOR_VERSION > 5 || ENGINE_MINOR_VERSION >= 8
	const TArray<UTexture*> UsedTextures = UMaterialEditingLibrary::GetMaterialUsedTextures(Material);
	#else
	TArray<UTexture*> UsedTextures;
	Material->GetUsedTextures(UsedTextures, EMaterialQualityLevel::High, true, GMaxRHIFeatureLevel, true);
	#endif
	for (UTexture* Texture : UsedTextures)
	{
		if (Texture)
		{
			Paths.Add(Texture->GetPathName());
		}
	}
	for (UObject* ReferencedObject : Material->GetReferencedTextures())
	{
		if (UTexture* Texture = Cast<UTexture>(ReferencedObject))
		{
			Paths.Add(Texture->GetPathName());
		}
	}

	TArray<FString> SortedPaths = Paths.Array();
	SortedPaths.Sort();
	return SortedPaths;
}

static TSharedPtr<FJsonObject> BuildVatMaterialAudit(
	UStaticMesh* StaticMesh,
	USkeletalMesh* SourceSkeletalMesh,
	UMassBattleATTDataAsset* DataAsset)
{
	TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
	TArray<TSharedPtr<FJsonValue>> Materials;
	int32 MaterialInstanceCount = 0;
	int32 ValidMaterialCount = 0;
	int32 SourceComparisonCount = 0;
	int32 BaseColorSourceMismatchCount = 0;
	const bool bBoneMode = DataAsset && DataAsset->Mode == EMassBattleATTMode::Bone;
	TMap<FName, bool> ExpectedSwitches;
	ExpectedSwitches.Add(TEXT("UseVAT"), true);
	ExpectedSwitches.Add(TEXT("BoneMode"), bBoneMode);
	ExpectedSwitches.Add(TEXT("LegacyAnimData"), false);
	ExpectedSwitches.Add(TEXT("UseUV0"), DataAsset && DataAsset->UVChannel == 0);
	ExpectedSwitches.Add(TEXT("UseUV1"), DataAsset && DataAsset->UVChannel == 1);
	ExpectedSwitches.Add(TEXT("UseUV2"), DataAsset && DataAsset->UVChannel == 2);
	ExpectedSwitches.Add(TEXT("UseUV3"), DataAsset && DataAsset->UVChannel == 3);
	if (bBoneMode)
	{
		ExpectedSwitches.Add(TEXT("UseTwoInfluences"), DataAsset->NumBoneInfluences == EMassBattleATTNumBoneInfluences::Two);
		ExpectedSwitches.Add(TEXT("UseFourInfluences"), DataAsset->NumBoneInfluences == EMassBattleATTNumBoneInfluences::Four);
	}
	if (StaticMesh)
	{
		TMap<int32, TArray<int32>> LODsBySlot;
		if (const FStaticMeshRenderData* RenderData = StaticMesh->GetRenderData())
		{
			for (int32 LODIndex = 0; LODIndex < RenderData->LODResources.Num(); ++LODIndex)
			{
				for (const FStaticMeshSection& Section : RenderData->LODResources[LODIndex].Sections)
				{
					LODsBySlot.FindOrAdd(Section.MaterialIndex).AddUnique(LODIndex);
				}
			}
		}
		for (int32 SlotIndex = 0; SlotIndex < StaticMesh->GetStaticMaterials().Num(); ++SlotIndex)
		{
			const FStaticMaterial& Slot = StaticMesh->GetStaticMaterials()[SlotIndex];
			TSharedPtr<FJsonObject> Material = MakeShared<FJsonObject>();
			Material->SetNumberField(TEXT("slot_index"), SlotIndex);
			Material->SetStringField(TEXT("slot_name"), Slot.MaterialSlotName.ToString());
			Material->SetStringField(TEXT("material"), AssetPath(Slot.MaterialInterface));
			UMaterialInterface* SourceMaterial = nullptr;
			if (SourceSkeletalMesh && SourceSkeletalMesh->GetMaterials().IsValidIndex(SlotIndex))
			{
				SourceMaterial = SourceSkeletalMesh->GetMaterials()[SlotIndex].MaterialInterface;
			}
			Material->SetStringField(TEXT("source_material"), AssetPath(SourceMaterial));
			const TArray<FString> SourceTexturePaths = GetSourceMaterialTexturePaths(SourceMaterial);
			TArray<TSharedPtr<FJsonValue>> SourceTextures;
			for (const FString& SourceTexturePath : SourceTexturePaths)
			{
				SourceTextures.Add(MakeShared<FJsonValueString>(SourceTexturePath));
			}
			Material->SetArrayField(TEXT("source_material_textures"), SourceTextures);
			UMaterialInstanceConstant* Instance = Cast<UMaterialInstanceConstant>(Slot.MaterialInterface);
			Material->SetBoolField(TEXT("is_material_instance_constant"), Instance != nullptr);
			if (Instance)
			{
				++MaterialInstanceCount;
				Material->SetStringField(TEXT("parent"), AssetPath(Instance->Parent));
				Material->SetObjectField(TEXT("global"), BuildMaterialParameterAssociationAudit(
					Instance, EMaterialParameterAssociation::GlobalParameter));
				Material->SetObjectField(TEXT("layer"), BuildMaterialParameterAssociationAudit(
					Instance, EMaterialParameterAssociation::LayerParameter));
				UTexture* GlobalBaseColor = UMaterialEditingLibrary::GetMaterialInstanceTextureParameterValue(
					Instance, TEXT("BaseColorTex"), EMaterialParameterAssociation::GlobalParameter);
				UTexture* LayerBaseColor = UMaterialEditingLibrary::GetMaterialInstanceTextureParameterValue(
					Instance, TEXT("BaseColorTex"), EMaterialParameterAssociation::LayerParameter);
				Material->SetStringField(TEXT("generated_base_color_global"), AssetPath(GlobalBaseColor));
				Material->SetStringField(TEXT("generated_base_color_layer"), AssetPath(LayerBaseColor));
				const bool bSourceComparisonAvailable = SourceMaterial && !SourceTexturePaths.IsEmpty();
				const bool bBaseColorMatchesSource = !bSourceComparisonAvailable
					|| (GlobalBaseColor && SourceTexturePaths.Contains(GlobalBaseColor->GetPathName()))
					|| (LayerBaseColor && SourceTexturePaths.Contains(LayerBaseColor->GetPathName()));
				Material->SetBoolField(TEXT("source_texture_comparison_available"), bSourceComparisonAvailable);
				Material->SetBoolField(TEXT("base_color_matches_source_material"), bBaseColorMatchesSource);
				if (bSourceComparisonAvailable)
				{
					++SourceComparisonCount;
					BaseColorSourceMismatchCount += bBaseColorMatchesSource ? 0 : 1;
				}
				TArray<TSharedPtr<FJsonValue>> ActualStaticSwitches;
				TSet<FName> FoundCriticalSwitches;
				int32 StaticSwitchMismatchCount = 0;
				const FStaticParameterSet StaticParameters = Instance->GetStaticParameters();
				TArray<FMaterialParameterInfo> DeclaredSwitches;
				TArray<FGuid> DeclaredSwitchGuids;
				Instance->GetAllStaticSwitchParameterInfo(DeclaredSwitches, DeclaredSwitchGuids);
				for (const FMaterialParameterInfo& ParameterInfo : DeclaredSwitches)
				{
					bool bValue = false;
					FGuid ExpressionGuid;
					const bool bResolved = Instance->GetStaticSwitchParameterValue(ParameterInfo, bValue, ExpressionGuid);
					const FStaticSwitchParameter* Override = StaticParameters.StaticSwitchParameters.FindByPredicate(
						[&](const FStaticSwitchParameter& Parameter) { return Parameter.ParameterInfo == ParameterInfo; });
					TSharedPtr<FJsonObject> Switch = MakeShared<FJsonObject>();
					Switch->SetStringField(TEXT("name"), ParameterInfo.Name.ToString());
					Switch->SetNumberField(TEXT("association"), static_cast<int32>(ParameterInfo.Association));
					Switch->SetNumberField(TEXT("index"), ParameterInfo.Index);
					Switch->SetBoolField(TEXT("resolved"), bResolved);
					Switch->SetBoolField(TEXT("overridden"), Override && Override->bOverride);
					Switch->SetBoolField(TEXT("value"), bValue);
					if (const bool* Expected = ExpectedSwitches.Find(ParameterInfo.Name))
					{
						FoundCriticalSwitches.Add(ParameterInfo.Name);
						Switch->SetBoolField(TEXT("expected"), *Expected);
						const bool bMatches = bResolved && bValue == *Expected;
						Switch->SetBoolField(TEXT("matches_expected"), bMatches);
						if (!bMatches)
						{
							++StaticSwitchMismatchCount;
						}
					}
					ActualStaticSwitches.Add(MakeShared<FJsonValueObject>(Switch));
				}
				Material->SetArrayField(TEXT("actual_static_switches"), ActualStaticSwitches);

				const FName SelectedUV(*FString::Printf(TEXT("UseUV%d"), DataAsset ? DataAsset->UVChannel : 0));
				const bool bCriticalSwitchesValid = FoundCriticalSwitches.Contains(TEXT("BoneMode"))
					&& FoundCriticalSwitches.Contains(SelectedUV) && StaticSwitchMismatchCount == 0;
				bool bTexturesValid = DataAsset != nullptr;
				if (DataAsset)
				{
					bTexturesValid = MaterialHasTextureValue(Instance, TEXT("AnimDataTex"),
						UMaterialEditingLibrary::GetMaterialInstanceTextureParameterValue(
							Instance, TEXT("AnimDataTex"), EMaterialParameterAssociation::LayerParameter));
					const TArray<int32>* SlotLODs = LODsBySlot.Find(SlotIndex);
					const int32 BakedLOD = DataAsset->StaticLODIndex;
					const TArray<int32> DefaultLODs = { BakedLOD };
					for (int32 LODIndex : SlotLODs ? *SlotLODs : DefaultLODs)
					{
						if (!bTexturesValid)
						{
							break;
						}

						if (bBoneMode)
						{
							bTexturesValid = MaterialHasTextureValue(Instance, TEXT("BonePositionTexture"), LoadVatTextureForLOD(DataAsset->BonePositionTexture, BakedLOD, LODIndex))
								&& MaterialHasTextureValue(Instance, TEXT("BoneRotationTexture"), LoadVatTextureForLOD(DataAsset->BoneRotationTexture, BakedLOD, LODIndex))
								&& MaterialHasTextureValue(Instance, TEXT("BoneWeightsTexture"), LoadVatTextureForLOD(DataAsset->BoneWeightTexture, BakedLOD, LODIndex));
						}
						else
						{
							bTexturesValid = MaterialHasTextureValue(Instance, TEXT("PositionTexture"), LoadVatTextureForLOD(DataAsset->VertexPositionTexture, BakedLOD, LODIndex))
								&& MaterialHasTextureValue(Instance, TEXT("NormalTexture"), LoadVatTextureForLOD(DataAsset->VertexNormalTexture, BakedLOD, LODIndex));
						}
					}
				}
				const bool bScalarsValid = DataAsset
					&& DataAsset->NumFrames > 0
					&& MaterialHasScalarValue(Instance, TEXT("NumFrames"), DataAsset->NumFrames)
					&& MaterialHasScalarValue(Instance, TEXT("SampleRate"), DataAsset->SampleRate);
				bool bBBoxValid = true;
				if (DataAsset && StaticMesh && StaticMesh == DataAsset->GetStaticMesh())
				{
					const FVector3f& ExpectedMinBox = bBoneMode ? DataAsset->BoneMinBBox : DataAsset->VertexMinBBox;
					const FVector3f& ExpectedSizeBox = bBoneMode ? DataAsset->BoneSizeBBox : DataAsset->VertexSizeBBox;
					bBBoxValid = MaterialHasVectorValue(Instance, TEXT("MinBBox"), ExpectedMinBox)
						&& MaterialHasVectorValue(Instance, TEXT("SizeBBox"), ExpectedSizeBox);
				}
				const bool bMaterialValid = bCriticalSwitchesValid && bTexturesValid && bScalarsValid && bBBoxValid;
				Material->SetNumberField(TEXT("critical_static_switch_count"), FoundCriticalSwitches.Num());
				Material->SetNumberField(TEXT("critical_static_switch_mismatch_count"), StaticSwitchMismatchCount);
				Material->SetBoolField(TEXT("critical_static_switches_valid"), bCriticalSwitchesValid);
				Material->SetBoolField(TEXT("vat_textures_valid"), bTexturesValid);
				Material->SetBoolField(TEXT("vat_scalars_valid"), bScalarsValid);
				Material->SetBoolField(TEXT("vat_bbox_valid"), bBBoxValid);
				Material->SetBoolField(TEXT("valid"), bMaterialValid);
				if (bMaterialValid)
				{
					++ValidMaterialCount;
				}
			}
			Materials.Add(MakeShared<FJsonValueObject>(Material));
		}
	}
	Result->SetBoolField(TEXT("valid"), StaticMesh != nullptr
		&& MaterialInstanceCount == Materials.Num()
		&& MaterialInstanceCount > 0
		&& ValidMaterialCount == MaterialInstanceCount);
	Result->SetNumberField(TEXT("material_count"), Materials.Num());
	Result->SetNumberField(TEXT("material_instance_count"), MaterialInstanceCount);
	Result->SetNumberField(TEXT("valid_material_count"), ValidMaterialCount);
	Result->SetNumberField(TEXT("source_texture_comparison_count"), SourceComparisonCount);
	Result->SetNumberField(TEXT("base_color_source_mismatch_count"), BaseColorSourceMismatchCount);
	Result->SetArrayField(TEXT("materials"), Materials);
	return Result;
}

static USkeletalMesh* DuplicateSkeletalComponentMesh(USkeletalMeshComponent* Component, USkeleton* RootSkeleton)
{
	USkeletalMesh* Source = Component ? Component->GetSkeletalMeshAsset() : nullptr;
	if (!Source)
	{
		return nullptr;
	}

	USkeletalMesh* Copy = DuplicateObject<USkeletalMesh>(Source, GetTransientPackage());
	if (!Copy)
	{
		return nullptr;
	}
	Copy->ClearFlags(RF_Public | RF_Standalone);
	Copy->SetFlags(RF_Transient);
	if (RootSkeleton)
	{
		Copy->SetSkeleton(RootSkeleton);
	}

	TArray<FSkeletalMaterial> Materials = Copy->GetMaterials();
	const int32 MaterialCount = FMath::Max(Materials.Num(), Component->GetNumMaterials());
	Materials.SetNum(MaterialCount);
	for (int32 MaterialIndex = 0; MaterialIndex < MaterialCount; ++MaterialIndex)
	{
		if (UMaterialInterface* EffectiveMaterial = Component->GetMaterial(MaterialIndex))
		{
			Materials[MaterialIndex].MaterialInterface = EffectiveMaterial;
		}
	}
	Copy->SetMaterials(Materials);
	return Copy;
}

static USkeletalMesh* ConvertStaticComponentToSkeletal(
	UStaticMeshComponent* Component,
	USkeletalMeshComponent* RootComponent,
	const FName BindBone,
	FString& OutError)
{
	UStaticMesh* Source = Component ? Component->GetStaticMesh() : nullptr;
	USkeletalMesh* RootMesh = RootComponent ? RootComponent->GetSkeletalMeshAsset() : nullptr;
	if (!Source || !RootMesh)
	{
		OutError = TEXT("Static component or root SkeletalMesh is missing.");
		return nullptr;
	}

	UStaticMesh* TransformedStaticMesh = DuplicateObject<UStaticMesh>(Source, GetTransientPackage());
	if (!TransformedStaticMesh)
	{
		OutError = FString::Printf(TEXT("Failed to duplicate StaticMesh: %s"), *Source->GetPathName());
		return nullptr;
	}
	TransformedStaticMesh->ClearFlags(RF_Public | RF_Standalone);
	TransformedStaticMesh->SetFlags(RF_Transient);
	for (int32 MaterialIndex = 0; MaterialIndex < Component->GetNumMaterials(); ++MaterialIndex)
	{
		TransformedStaticMesh->SetMaterial(MaterialIndex, Component->GetMaterial(MaterialIndex));
	}

	FTransform ComponentToRoot;
	// StaticToSkeletalMeshConverter assigns the requested bone weight but does not
	// change vertex coordinates into that bone's local space. Skeletal vertices
	// must therefore enter in reference-pose model space. Baking the spawned
	// component's evaluated socket transform here would apply the hand animation
	// once now and a second time during normal skinning/VAT playback.
	if (!ResolveReferenceComponentToRoot(Component, RootComponent, ComponentToRoot, OutError))
	{
		OutError = FString::Printf(
			TEXT("Failed to convert StaticMesh component %s into root reference-pose model space: %s"),
			*Component->GetName(),
			*OutError);
		return nullptr;
	}
	bool bTransformedAnyLod = false;
	for (int32 LodIndex = 0; LodIndex < TransformedStaticMesh->GetNumSourceModels(); ++LodIndex)
	{
		FMeshDescription* MeshDescription = TransformedStaticMesh->GetMeshDescription(LodIndex);
		if (!MeshDescription)
		{
			continue;
		}
		// ModifyMeshDescription returns transaction state, not editability. Transient
		// duplicates legitimately return false, so load first and do not branch on it.
		TransformedStaticMesh->ModifyMeshDescription(LodIndex, false);
		FStaticMeshOperations::ApplyTransform(*MeshDescription, ComponentToRoot, true);
		TransformedStaticMesh->CommitMeshDescription(LodIndex);
		bTransformedAnyLod = true;
	}
	if (!bTransformedAnyLod)
	{
		OutError = FString::Printf(TEXT("StaticMesh has no editable source MeshDescription: %s"), *Source->GetPathName());
		return nullptr;
	}
	TransformedStaticMesh->Build(true);

	USkeletalMesh* ConvertedMesh = NewObject<USkeletalMesh>(GetTransientPackage(), NAME_None, RF_Transient);
	if (!FStaticToSkeletalMeshConverter::InitializeSkeletalMeshFromStaticMesh(
		ConvertedMesh,
		TransformedStaticMesh,
		RootMesh->GetRefSkeleton(),
		BindBone))
	{
		OutError = FString::Printf(TEXT("Failed to convert StaticMesh %s and bind it to bone %s."), *Source->GetPathName(), *BindBone.ToString());
		return nullptr;
	}
	ConvertedMesh->SetSkeleton(RootMesh->GetSkeleton());
	return ConvertedMesh;
}

struct FAssemblyMaterialRegistry
{
	TMap<FName, UMaterialInterface*> MaterialsBySlot;

	FName ResolveSlot(FName RequestedSlot, UMaterialInterface* Material)
	{
		FString BaseName = RequestedSlot.IsNone()
			? (Material ? Material->GetName() : TEXT("Material"))
			: RequestedSlot.ToString();
		BaseName = ObjectTools::SanitizeObjectName(BaseName);
		if (BaseName.IsEmpty())
		{
			BaseName = TEXT("Material");
		}

		FName Candidate(*BaseName);
		if (UMaterialInterface** Existing = MaterialsBySlot.Find(Candidate))
		{
			if (*Existing == Material)
			{
				return Candidate;
			}

			const FString MaterialSuffix = ObjectTools::SanitizeObjectName(Material ? Material->GetName() : TEXT("None"));
			for (int32 SuffixIndex = 1; ; ++SuffixIndex)
			{
				const FString Suffix = SuffixIndex == 1
					? MaterialSuffix
					: FString::Printf(TEXT("%s_%d"), *MaterialSuffix, SuffixIndex);
				Candidate = FName(*(BaseName + TEXT("_") + Suffix));
				UMaterialInterface** SuffixedExisting = MaterialsBySlot.Find(Candidate);
				if (!SuffixedExisting)
				{
					break;
				}
				if (*SuffixedExisting == Material)
				{
					return Candidate;
				}
			}
		}

		MaterialsBySlot.Add(Candidate, Material);
		return Candidate;
	}
};

static int32 ResolveSourceMaterialIndex(const FName SlotName, const TArray<FSkeletalMaterial>& Materials, int32 PolygonGroupIndex)
{
	for (int32 MaterialIndex = 0; MaterialIndex < Materials.Num(); ++MaterialIndex)
	{
		const FSkeletalMaterial& Material = Materials[MaterialIndex];
		if (Material.MaterialSlotName == SlotName
#if WITH_EDITORONLY_DATA
			|| Material.ImportedMaterialSlotName == SlotName
#endif
		)
		{
			return MaterialIndex;
		}
	}

	if (Materials.IsValidIndex(PolygonGroupIndex))
	{
		return PolygonGroupIndex;
	}
	return Materials.Num() == 1 ? 0 : INDEX_NONE;
}

static void NormalizeMaterialSlots(
	FMeshDescription& MeshDescription,
	const USkeletalMesh* SourceMesh,
	FAssemblyMaterialRegistry& Registry)
{
	FStaticMeshAttributes Attributes(MeshDescription);
	Attributes.Register();
	TPolygonGroupAttributesRef<FName> SlotNames = Attributes.GetPolygonGroupMaterialSlotNames();
	const TArray<FSkeletalMaterial>& Materials = SourceMesh->GetMaterials();

	for (const FPolygonGroupID PolygonGroupID : MeshDescription.PolygonGroups().GetElementIDs())
	{
		const FName SourceSlot = SlotNames[PolygonGroupID];
		const int32 MaterialIndex = ResolveSourceMaterialIndex(SourceSlot, Materials, PolygonGroupID.GetValue());
		UMaterialInterface* Material = Materials.IsValidIndex(MaterialIndex)
			? Materials[MaterialIndex].MaterialInterface
			: nullptr;
		FName RequestedSlot = SourceSlot;
		if (RequestedSlot.IsNone() && Materials.IsValidIndex(MaterialIndex))
		{
			RequestedSlot = Materials[MaterialIndex].MaterialSlotName;
		}
		SlotNames[PolygonGroupID] = Registry.ResolveSlot(RequestedSlot, Material);
	}
}

static bool BuildBoneRemap(
	const USkeletalMesh* SourceMesh,
	const FReferenceSkeleton& TargetReferenceSkeleton,
	TArray<FBoneIndexType>& OutRemap,
	FString& OutError)
{
	const FReferenceSkeleton& SourceReferenceSkeleton = SourceMesh->GetRefSkeleton();
	OutRemap.Reset(SourceReferenceSkeleton.GetRawBoneNum());
	for (int32 SourceBoneIndex = 0; SourceBoneIndex < SourceReferenceSkeleton.GetRawBoneNum(); ++SourceBoneIndex)
	{
		const FName BoneName = SourceReferenceSkeleton.GetRawRefBoneInfo()[SourceBoneIndex].Name;
		const int32 TargetBoneIndex = TargetReferenceSkeleton.FindBoneIndex(BoneName);
		if (TargetBoneIndex == INDEX_NONE)
		{
			OutError = FString::Printf(
				TEXT("Source mesh %s contains bone %s, which is missing from the root reference skeleton."),
				*SourceMesh->GetPathName(),
				*BoneName.ToString());
			return false;
		}
		OutRemap.Add(static_cast<FBoneIndexType>(TargetBoneIndex));
	}
	return true;
}

static bool MergeSkeletalMeshDescriptions(
	const TArray<USkeletalMesh*>& MeshesToMerge,
	const FReferenceSkeleton& TargetReferenceSkeleton,
	FMeshDescription& OutMeshDescription,
	TArray<FSkeletalMaterial>& OutMaterials,
	FString& OutError)
{
	if (MeshesToMerge.IsEmpty())
	{
		OutError = TEXT("No skeletal mesh parts were supplied for editor-source assembly.");
		return false;
	}

	FAssemblyMaterialRegistry MaterialRegistry;
	bool bHasMergedMesh = false;
	for (USkeletalMesh* SourceMesh : MeshesToMerge)
	{
		if (!SourceMesh)
		{
			OutError = TEXT("A null skeletal mesh part was supplied for editor-source assembly.");
			return false;
		}

		FMeshDescription SourceDescription;
		if (!SourceMesh->CloneMeshDescription(0, SourceDescription))
		{
			OutError = FString::Printf(
				TEXT("Skeletal mesh part has no editable LOD0 MeshDescription: %s"),
				*SourceMesh->GetPathName());
			return false;
		}

		FSkeletalMeshAttributes SourceAttributes(SourceDescription);
		SourceAttributes.Register(true);
		FElementIDRemappings SourceRemappings;
		SourceDescription.Compact(SourceRemappings);
		NormalizeMaterialSlots(SourceDescription, SourceMesh, MaterialRegistry);

		if (!bHasMergedMesh)
		{
			OutMeshDescription = MoveTemp(SourceDescription);
			bHasMergedMesh = true;
			continue;
		}

		const int32 TargetVertexOffset = OutMeshDescription.Vertices().GetArraySize();
		FStaticMeshOperations::FAppendSettings GeometrySettings;
		FStaticMeshOperations::AppendMeshDescription(SourceDescription, OutMeshDescription, GeometrySettings);

		FSkeletalMeshOperations::FSkeletalMeshAppendSettings SkinSettings;
		SkinSettings.SourceVertexIDOffset = TargetVertexOffset;
		SkinSettings.bAppendVertexAttributes = true;
		if (!BuildBoneRemap(SourceMesh, TargetReferenceSkeleton, SkinSettings.SourceRemapBoneIndex, OutError))
		{
			return false;
		}
		FSkeletalMeshOperations::AppendSkinWeight(SourceDescription, OutMeshDescription, SkinSettings);
	}

	bool bInfluenceCountLimitHit = false;
	FSkeletalMeshOperations::ValidateAndFixInfluences(OutMeshDescription, bInfluenceCountLimitHit);
	if (bInfluenceCountLimitHit)
	{
		OutError = TEXT("Merged mesh exceeds the supported per-vertex bone influence count.");
		return false;
	}

	FElementIDRemappings MergedRemappings;
	OutMeshDescription.Compact(MergedRemappings);
	OutMeshDescription.BuildIndexers();

	FStaticMeshConstAttributes MergedAttributes(OutMeshDescription);
	TPolygonGroupAttributesConstRef<FName> MergedSlotNames = MergedAttributes.GetPolygonGroupMaterialSlotNames();
	TSet<FName> AddedSlots;
	for (const FPolygonGroupID PolygonGroupID : OutMeshDescription.PolygonGroups().GetElementIDs())
	{
		const FName SlotName = MergedSlotNames[PolygonGroupID];
		if (AddedSlots.Contains(SlotName))
		{
			continue;
		}
		AddedSlots.Add(SlotName);
		UMaterialInterface* const* Material = MaterialRegistry.MaterialsBySlot.Find(SlotName);
		OutMaterials.Add(FSkeletalMaterial(Material ? *Material : nullptr, SlotName, SlotName));
	}

	if (OutMeshDescription.Vertices().Num() == 0 || OutMeshDescription.Triangles().Num() == 0)
	{
		OutError = TEXT("Merged editor MeshDescription contains no renderable geometry.");
		return false;
	}
	return true;
}

static USkeletalMesh* CreatePersistentAssembledSkeletalMesh(
	UPackage* Package,
	const FString& AssetName,
	USkeletalMesh* RootMesh,
	const TArray<USkeletalMesh*>& MeshesToMerge,
	USkeletalMesh* ExistingMesh,
	FString& OutError)
{
	if (!Package || !RootMesh)
	{
		OutError = TEXT("Assembly package or root SkeletalMesh is missing.");
		return nullptr;
	}

	FMeshDescription MergedMeshDescription;
	TArray<FSkeletalMaterial> MergedMaterials;
	if (!MergeSkeletalMeshDescriptions(
		MeshesToMerge,
		RootMesh->GetRefSkeleton(),
		MergedMeshDescription,
		MergedMaterials,
		OutError))
	{
		return nullptr;
	}

	USkeletalMesh* AssembledMesh = ExistingMesh;
	if (AssembledMesh)
	{
		AssembledMesh->Modify();
		AssembledMesh->PreEditChange(nullptr);
		#if ENGINE_MAJOR_VERSION > 5 || ENGINE_MINOR_VERSION >= 8
		AssembledMesh->Clear();
		#else
		AssembledMesh->UnregisterAllMorphTarget();
		if (FSkeletalMeshModel* PreviousModel = AssembledMesh->GetImportedModel())
		{
			PreviousModel->EmptyOriginalReductionSourceMeshData();
			PreviousModel->LODModels.Empty();
			PreviousModel->InlineReductionCacheDatas.Empty();
		}
		AssembledMesh->ResetLODInfo();
		AssembledMesh->GetMaterials().Empty();
		AssembledMesh->GetRefSkeleton().Empty();
		AssembledMesh->SetSkeleton(nullptr);
		AssembledMesh->SetPhysicsAsset(nullptr);
		AssembledMesh->GetRefBasesInvMatrix().Empty();
		AssembledMesh->GetMeshOnlySocketList().Empty();
		AssembledMesh->GetNodeMappingData().Empty();
		AssembledMesh->GetMeshClothingAssets().Empty();
		AssembledMesh->SetHasActiveClothingAssets(false);
		AssembledMesh->GetSkinWeightProfiles().Empty();
		AssembledMesh->ReleaseResources();
		AssembledMesh->InvalidateDeriveDataCacheGUID();
		#endif
		AssembledMesh->SetFlags(RF_Public | RF_Standalone | RF_Transactional);
	}
	else
	{
		AssembledMesh = NewObject<USkeletalMesh>(
			Package,
			*AssetName,
			RF_Public | RF_Standalone | RF_Transactional);
	}
	if (!AssembledMesh)
	{
		OutError = FString::Printf(TEXT("Failed to allocate assembled SkeletalMesh: %s"), *AssetName);
		return nullptr;
	}

	if (!ExistingMesh)
	{
		AssembledMesh->PreEditChange(nullptr);
	}
	AssembledMesh->SetSkeleton(RootMesh->GetSkeleton());
	AssembledMesh->SetRefSkeleton(RootMesh->GetRefSkeleton());
	AssembledMesh->CalculateInvRefMatrices();
	AssembledMesh->SetMaterials(MergedMaterials);

	FSkeletalMeshModel* ImportedModel = AssembledMesh->GetImportedModel();
	if (!ImportedModel)
	{
		OutError = TEXT("Failed to allocate SkeletalMesh imported model storage.");
		return nullptr;
	}
	ImportedModel->LODModels.Add(new FSkeletalMeshLODModel);
	FSkeletalMeshLODInfo& LODInfo = AssembledMesh->AddLODInfo();
	if (const FSkeletalMeshLODInfo* RootLODInfo = RootMesh->GetLODInfo(0))
	{
		LODInfo.BuildSettings = RootLODInfo->BuildSettings;
		LODInfo.ScreenSize = RootLODInfo->ScreenSize;
		LODInfo.LODHysteresis = RootLODInfo->LODHysteresis;
	}
	LODInfo.ReductionSettings.NumOfTrianglesPercentage = 1.0f;
	LODInfo.ReductionSettings.MaxNumOfTriangles = MAX_uint32;
	LODInfo.ReductionSettings.MaxNumOfTrianglesPercentage = MAX_uint32;
	LODInfo.ReductionSettings.NumOfVertPercentage = 1.0f;
	LODInfo.ReductionSettings.MaxNumOfVerts = MAX_uint32;
	LODInfo.ReductionSettings.MaxNumOfVertsPercentage = MAX_uint32;
	LODInfo.ReductionSettings.MaxDeviationPercentage = 0.0f;
	LODInfo.bAllowCPUAccess = true;

	if (!AssembledMesh->CreateMeshDescription(0, MoveTemp(MergedMeshDescription)))
	{
		OutError = TEXT("Failed to create LOD0 source MeshDescription on the assembled SkeletalMesh.");
		return nullptr;
	}
	USkeletalMesh::FCommitMeshDescriptionParams CommitParams;
	CommitParams.bForceUpdate = true;
	if (!AssembledMesh->CommitMeshDescription(0, CommitParams))
	{
		OutError = TEXT("Failed to commit LOD0 source MeshDescription on the assembled SkeletalMesh.");
		return nullptr;
	}

	AssembledMesh->PostEditChange();
	FSkinnedAssetCompilingManager::Get().FinishCompilation({ AssembledMesh });
	FSkeletalMeshRenderData* RenderData = AssembledMesh->GetResourceForRendering();
	if (!AssembledMesh->HasMeshDescription(0) || !RenderData || RenderData->LODRenderData.IsEmpty())
	{
		OutError = TEXT("Assembled SkeletalMesh did not retain both editable source data and render LOD data after build.");
		return nullptr;
	}

	AssembledMesh->MarkPackageDirty();
	return AssembledMesh;
}

static TSharedPtr<FJsonObject> CreateAssembledSkeletalMesh(const TSharedPtr<FJsonObject>& Spec, bool bSaveAssets, AActor* SourceActor = nullptr)
{
	FActorAssemblyContext Context;
	TSharedPtr<FJsonObject> Inspection = BuildInspectionResult(Spec, Context, SourceActor);
	bool bCanAssemble = false;
	Inspection->TryGetBoolField(TEXT("can_assemble"), bCanAssemble);
	if (!bCanAssemble)
	{
		TSharedPtr<FJsonObject> Result = MakeResult(false);
		Result->SetStringField(TEXT("error"), TEXT("Actor assembly inspection failed; no asset was written."));
		Result->SetObjectField(TEXT("inspection"), Inspection);
		return Result;
	}

	FString PackageName;
	FString AssetName;
	FString ObjectPath;
	FString PathError;
	if (!ResolveAssemblyOutput(Spec, PackageName, AssetName, ObjectPath, PathError))
	{
		TSharedPtr<FJsonObject> Result = MakeResult(false);
		Result->SetStringField(TEXT("error"), PathError);
		Result->SetObjectField(TEXT("inspection"), Inspection);
		return Result;
	}

	bool bOverwriteExisting = false;
	Spec->TryGetBoolField(TEXT("overwrite_existing"), bOverwriteExisting);
	USkeletalMesh* ExistingMesh = LoadAsset<USkeletalMesh>(ObjectPath);
	if (ExistingMesh && !bOverwriteExisting)
	{
		TSharedPtr<FJsonObject> Result = MakeResult(false);
		Result->SetStringField(TEXT("error"), FString::Printf(TEXT("Assembled SkeletalMesh already exists; pass overwrite_existing=true to replace it: %s"), *ObjectPath));
		Result->SetObjectField(TEXT("inspection"), Inspection);
		return Result;
	}
	UPackage* Package = ExistingMesh ? ExistingMesh->GetOutermost() : CreatePackage(*PackageName);
	if (!Package)
	{
		TSharedPtr<FJsonObject> Result = MakeResult(false);
		Result->SetStringField(TEXT("error"), FString::Printf(TEXT("Failed to create assembled SkeletalMesh package: %s"), *PackageName));
		Result->SetObjectField(TEXT("inspection"), Inspection);
		return Result;
	}

	USkeletalMesh* RootMesh = Context.RootSkeletalComponent->GetSkeletalMeshAsset();
	USkeleton* RootSkeleton = RootMesh->GetSkeleton();
	TArray<USkeletalMesh*> MeshesToMerge;
	for (USkeletalMeshComponent* Component : Context.SkeletalComponents)
	{
		USkeletalMesh* Copy = DuplicateSkeletalComponentMesh(Component, RootSkeleton);
		if (!Copy)
		{
			TSharedPtr<FJsonObject> Result = MakeResult(false);
			Result->SetStringField(TEXT("error"), FString::Printf(TEXT("Failed to prepare skeletal component: %s"), *Component->GetName()));
			Result->SetObjectField(TEXT("inspection"), Inspection);
			return Result;
		}
		MeshesToMerge.Add(Copy);
	}

	for (UStaticMeshComponent* Component : Context.StaticComponents)
	{
		const FName BindBone(ResolveBindBone(Component, Context));
		FString ConvertError;
		USkeletalMesh* ConvertedMesh = ConvertStaticComponentToSkeletal(Component, Context.RootSkeletalComponent, BindBone, ConvertError);
		if (!ConvertedMesh)
		{
			TSharedPtr<FJsonObject> Result = MakeResult(false);
			Result->SetStringField(TEXT("error"), ConvertError);
			Result->SetStringField(TEXT("failed_component"), Component->GetName());
			Result->SetObjectField(TEXT("inspection"), Inspection);
			return Result;
		}
		MeshesToMerge.Add(ConvertedMesh);
	}

	FString AssemblyError;
	USkeletalMesh* AssembledMesh = CreatePersistentAssembledSkeletalMesh(
		Package,
		AssetName,
		RootMesh,
		MeshesToMerge,
		ExistingMesh,
		AssemblyError);
	if (!AssembledMesh)
	{
		TSharedPtr<FJsonObject> Result = MakeResult(false);
		Result->SetStringField(TEXT("error"), AssemblyError.IsEmpty() ? TEXT("Persistent SkeletalMesh assembly failed.") : AssemblyError);
		Result->SetObjectField(TEXT("inspection"), Inspection);
		return Result;
	}
	if (!ExistingMesh)
	{
		FAssetRegistryModule::AssetCreated(AssembledMesh);
	}

	if (bSaveAssets)
	{
		const FString PackageFilename = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetAssetPackageExtension());
		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		SaveArgs.SaveFlags = SAVE_NoError;
		if (!UPackage::SavePackage(Package, AssembledMesh, *PackageFilename, SaveArgs))
		{
			TSharedPtr<FJsonObject> Result = MakeResult(false);
			Result->SetStringField(TEXT("error"), FString::Printf(TEXT("Failed to save assembled SkeletalMesh package: %s"), *PackageName));
			Result->SetObjectField(TEXT("inspection"), Inspection);
			return Result;
		}
	}

	TArray<TSharedPtr<FJsonValue>> MaterialSlots;
	for (const FSkeletalMaterial& Material : AssembledMesh->GetMaterials())
	{
		TSharedPtr<FJsonObject> Slot = MakeShared<FJsonObject>();
		Slot->SetStringField(TEXT("slot_name"), Material.MaterialSlotName.ToString());
		Slot->SetStringField(TEXT("material"), AssetPath(Material.MaterialInterface));
		MaterialSlots.Add(MakeShared<FJsonValueObject>(Slot));
	}

	TSharedPtr<FJsonObject> Result = MakeResult(true);
	Result->SetStringField(TEXT("assembled_skeletal_mesh"), AssembledMesh->GetPathName());
	Result->SetStringField(TEXT("assembly_method"), TEXT("persistent_editor_mesh_description"));
	Result->SetNumberField(TEXT("source_skeletal_components"), Context.SkeletalComponents.Num());
	Result->SetNumberField(TEXT("source_static_components"), Context.StaticComponents.Num());
	Result->SetNumberField(TEXT("source_model_count"), AssembledMesh->GetNumSourceModels());
	Result->SetBoolField(TEXT("has_editable_mesh_description"), AssembledMesh->HasMeshDescription(0));
	if (const FSkeletalMeshRenderData* RenderData = AssembledMesh->GetResourceForRendering())
	{
		Result->SetNumberField(TEXT("render_lod_count"), RenderData->LODRenderData.Num());
		if (!RenderData->LODRenderData.IsEmpty())
		{
			const FSkeletalMeshLODRenderData& LOD0 = RenderData->LODRenderData[0];
			int32 TriangleCount = 0;
			for (const FSkelMeshRenderSection& Section : LOD0.RenderSections)
			{
				TriangleCount += Section.NumTriangles;
			}
			Result->SetNumberField(TEXT("lod0_vertex_count"), LOD0.GetNumVertices());
			Result->SetNumberField(TEXT("lod0_triangle_count"), TriangleCount);
		}
	}
	Result->SetNumberField(TEXT("material_slot_count"), MaterialSlots.Num());
	Result->SetArrayField(TEXT("material_slots"), MaterialSlots);
	Result->SetObjectField(TEXT("skin_weights"), BuildSkinWeightAudit(AssembledMesh));
	Result->SetBoolField(TEXT("saved"), bSaveAssets);
	Result->SetObjectField(TEXT("inspection"), Inspection);
	return Result;
}
static TSharedPtr<FJsonObject> MakeVatSourceSpec(const FMassBattleMCPVatSource& Source, FString& OutError)
{
	TSharedPtr<FJsonObject> Spec = MakeShared<FJsonObject>();
	if (Source.SourceType == EMassBattleMCPVatSourceType::ActorInstance)
	{
		if (!IsValid(Source.ActorInstance) || Source.ActorInstance->IsTemplate())
		{
			OutError = TEXT("Source is Actor Instance, but no valid Actor is selected.");
			return nullptr;
		}
		return Spec;
	}
	UClass* ActorClass = Source.ActorBlueprint ? Source.ActorBlueprint->GeneratedClass.Get() : Source.ActorClass.Get();
	if (Source.SourceType != EMassBattleMCPVatSourceType::ActorBlueprint
		|| !ActorClass || !ActorClass->IsChildOf(AActor::StaticClass()) || ActorClass->HasAnyClassFlags(CLASS_Abstract))
	{
		OutError = TEXT("Source is Actor Blueprint, but no valid Actor Blueprint is selected.");
		return nullptr;
	}
	Spec->SetStringField(TEXT("actor_class"), ActorClass->GetPathName());
	return Spec;
}

} // namespace MassBattleActorUnitEditorMCP

bool UMassBattleUnitEditorMCPApi::ResolveVatSourceDefaults(
	const FMassBattleMCPVatSource& Source,
	const FString& SearchPath, const FString& PackagePath, const FString& UnitName,
	USkeletalMesh*& OutPreviewSkeletalMesh,
	FString& OutSearchPath, FString& OutPackagePath, FString& OutUnitName,
	FString& OutErrorMessage)
{
	using namespace MassBattleActorUnitEditorMCP;
	OutPreviewSkeletalMesh = nullptr;
	OutSearchPath = SearchPath.TrimStartAndEnd();
	OutPackagePath = PackagePath.TrimStartAndEnd();
	OutPackagePath.RemoveFromEnd(TEXT("/"));
	OutUnitName = ObjectTools::SanitizeObjectName(UnitName.TrimStartAndEnd());
	OutErrorMessage.Reset();
	if (Source.SourceType == EMassBattleMCPVatSourceType::SkeletalMesh)
	{
		OutPreviewSkeletalMesh = Source.SkeletalMesh;
	}
	else
	{
		TSharedPtr<FJsonObject> Spec = MakeVatSourceSpec(Source, OutErrorMessage);
		if (!Spec) return false;
		FActorAssemblyContext Context;
		AActor* Instance = Source.SourceType == EMassBattleMCPVatSourceType::ActorInstance ? Source.ActorInstance.Get() : nullptr;
		TSharedPtr<FJsonObject> Inspection = BuildInspectionResult(Spec, Context, Instance);
		if (!Inspection->GetBoolField(TEXT("can_assemble")))
		{
			OutErrorMessage = ToJsonString(Inspection);
			return false;
		}
		OutPreviewSkeletalMesh = Context.RootSkeletalComponent->GetSkeletalMeshAsset();
	}
	if (!IsValid(OutPreviewSkeletalMesh))
	{
		OutErrorMessage = TEXT("The selected source has no valid Skeletal Mesh.");
		return false;
	}
	const FString SourceDirectory = FPackageName::GetLongPackagePath(OutPreviewSkeletalMesh->GetOutermost()->GetName());
	if (OutUnitName.IsEmpty()) OutUnitName = ObjectTools::SanitizeObjectName(OutPreviewSkeletalMesh->GetName());
	if (OutSearchPath.IsEmpty()) OutSearchPath = SourceDirectory;
	if (OutPackagePath.IsEmpty()) OutPackagePath = SourceDirectory / (TEXT("Gen_") + OutUnitName);
	return !OutUnitName.IsEmpty() && !OutPackagePath.IsEmpty();
}

bool UMassBattleUnitEditorMCPApi::PrepareVatSourceMesh(
	const FMassBattleMCPVatSource& Source,
	FString& SearchPath, FString& PackagePath, FString& UnitName,
	USkeletalMesh*& OutSkeletalMesh, bool& bOutUsedActor,
	FString& OutSearchPath, FString& OutErrorMessage)
{
	using namespace MassBattleActorUnitEditorMCP;
	OutSkeletalMesh = nullptr;
	bOutUsedActor = Source.SourceType != EMassBattleMCPVatSourceType::SkeletalMesh;
	OutSearchPath.Reset();
	USkeletalMesh* PreviewMesh = nullptr;
	FString ResolvedSearchPath, ResolvedPackagePath, ResolvedUnitName;
	if (!ResolveVatSourceDefaults(Source, SearchPath, PackagePath, UnitName,
		PreviewMesh, ResolvedSearchPath, ResolvedPackagePath, ResolvedUnitName, OutErrorMessage)) return false;
	SearchPath = MoveTemp(ResolvedSearchPath);
	PackagePath = MoveTemp(ResolvedPackagePath);
	UnitName = MoveTemp(ResolvedUnitName);
	OutSearchPath = SearchPath;
	if (!bOutUsedActor)
	{
		OutSkeletalMesh = PreviewMesh;
		return true;
	}
	TSharedPtr<FJsonObject> Spec = MakeVatSourceSpec(Source, OutErrorMessage);
	if (!Spec) return false;
	Spec->SetStringField(TEXT("target_package_path"), PackagePath);
	Spec->SetStringField(TEXT("unit_name"), UnitName);
	Spec->SetStringField(TEXT("assembled_skeletal_mesh_name"), TEXT("SKM_") + UnitName + TEXT("_ActorSource"));
	Spec->SetBoolField(TEXT("overwrite_existing"), true);
	AActor* Instance = Source.SourceType == EMassBattleMCPVatSourceType::ActorInstance ? Source.ActorInstance.Get() : nullptr;
	TSharedPtr<FJsonObject> Result = CreateAssembledSkeletalMesh(Spec, true, Instance);
	if (!Result->GetBoolField(TEXT("success")))
	{
		OutErrorMessage = ToJsonString(Result);
		return false;
	}
	OutSkeletalMesh = LoadAsset<USkeletalMesh>(GetStringField(Result, TEXT("assembled_skeletal_mesh")));
	if (!OutSkeletalMesh) OutErrorMessage = TEXT("The assembled Skeletal Mesh could not be resolved.");
	return OutSkeletalMesh != nullptr;
}

FString UMassBattleUnitEditorMCPApi::MCP_EditorInspectActorAssembly(const FString& ActorPath, const FString& OptionsJson)
{
	TSharedPtr<FJsonObject> Spec = MassBattleActorUnitEditorMCP::ParseObject(OptionsJson);
	if (!Spec.IsValid())
	{
		return MassBattleActorUnitEditorMCP::MakeError(TEXT("OptionsJson is not valid JSON."));
	}
	if (!ActorPath.TrimStartAndEnd().IsEmpty())
	{
		Spec->SetStringField(TEXT("actor_class"), ActorPath);
	}

	MassBattleActorUnitEditorMCP::FActorAssemblyContext Context;
	return MassBattleActorUnitEditorMCP::ToJsonString(MassBattleActorUnitEditorMCP::BuildInspectionResult(Spec, Context));
}

namespace MassBattleActorUnitEditorMCP
{
struct FTextureSourceView
{
	TArray64<uint8> MipData;
	int32 Width = 0;
	int32 Height = 0;
	ETextureSourceFormat Format = TSF_Invalid;
	bool bValid = false;

	bool Load(UTexture2D* Tex)
	{
		bValid = false;
		if (!Tex || !Tex->Source.IsValid())
		{
			return false;
		}
		Width = Tex->Source.GetSizeX();
		Height = Tex->Source.GetSizeY();
		Format = Tex->Source.GetFormat();
		if (Width <= 0 || Height <= 0)
		{
			return false;
		}
		if (!Tex->Source.GetMipData(MipData, 0))
		{
			return false;
		}
		bValid = true;
		return true;
	}

	FVector4f Sample(int32 X, int32 Y) const
	{
		if (!bValid)
		{
			return FVector4f::Zero();
		}
		X = FMath::Clamp(X, 0, Width - 1);
		Y = FMath::Clamp(Y, 0, Height - 1);
		const int64 PixelIdx = static_cast<int64>(Y) * Width + X;
		switch (Format)
		{
			case TSF_BGRA8:
			{
				const int64 Off = PixelIdx * 4;
				if (Off + 4 > MipData.Num()) return FVector4f::Zero();
				const uint8* P = MipData.GetData() + Off;
				return FVector4f(P[2] / 255.0f, P[1] / 255.0f, P[0] / 255.0f, P[3] / 255.0f);
			}
			case TSF_RGBA16:
			{
				const int64 Off = PixelIdx * 8;
				if (Off + 8 > MipData.Num()) return FVector4f::Zero();
				const uint16* P = reinterpret_cast<const uint16*>(MipData.GetData() + Off);
				return FVector4f(P[0] / 65535.0f, P[1] / 65535.0f, P[2] / 65535.0f, P[3] / 65535.0f);
			}
			case TSF_RGBA16F:
			{
				const int64 Off = PixelIdx * 8;
				if (Off + 8 > MipData.Num()) return FVector4f::Zero();
				const FFloat16* P = reinterpret_cast<const FFloat16*>(MipData.GetData() + Off);
				return FVector4f(P[0].GetFloat(), P[1].GetFloat(), P[2].GetFloat(), P[3].GetFloat());
			}
			case TSF_RGBA32F:
			{
				const int64 Off = PixelIdx * 16;
				if (Off + 16 > MipData.Num()) return FVector4f::Zero();
				const float* P = reinterpret_cast<const float*>(MipData.GetData() + Off);
				return FVector4f(P[0], P[1], P[2], P[3]);
			}
			case TSF_G8:
			{
				if (PixelIdx >= MipData.Num()) return FVector4f::Zero();
				const float V = MipData[PixelIdx] / 255.0f;
				return FVector4f(V, V, V, 1.0f);
			}
			case TSF_G16:
			{
				const int64 Off = PixelIdx * 2;
				if (Off + 2 > MipData.Num()) return FVector4f::Zero();
				const uint16* P = reinterpret_cast<const uint16*>(MipData.GetData() + Off);
				const float V = P[0] / 65535.0f;
				return FVector4f(V, V, V, 1.0f);
			}
			default:
				return FVector4f::Zero();
		}
	}

	FVector4f SampleUV(float U, float V) const
	{
		if (!bValid)
		{
			return FVector4f::Zero();
		}
		const int32 X = FMath::Clamp(FMath::FloorToInt(U * Width), 0, Width - 1);
		const int32 Y = FMath::Clamp(FMath::FloorToInt(V * Height), 0, Height - 1);
		return Sample(X, Y);
	}
};

static bool IsFinite4(const FVector4f& V)
{
	return FMath::IsFinite(V.X) && FMath::IsFinite(V.Y) && FMath::IsFinite(V.Z) && FMath::IsFinite(V.W);
}

static bool IsFinite3(const FVector3f& V)
{
	return FMath::IsFinite(V.X) && FMath::IsFinite(V.Y) && FMath::IsFinite(V.Z);
}

static FVector3f RotateAxisAngleCpu(const FVector3f& V, const FVector3f& Axis, float AngleFraction)
{
	const float LenSq = Axis.SizeSquared();
	if (!FMath::IsFinite(LenSq) || LenSq < 1e-8f)
	{
		return V;
	}
	const float Radians = AngleFraction * (2.0f * PI);
	const FVector3f A = Axis / FMath::Sqrt(LenSq);
	const float C = FMath::Cos(Radians);
	const float S = FMath::Sin(Radians);
	return V * C + FVector3f::CrossProduct(A, V) * S + A * FVector3f::DotProduct(A, V) * (1.0f - C);
}

static bool ReadEffectiveSwitch(UMaterialInstanceConstant* MI, const FName Name)
{
	if (!MI) return false;
	const bool bG = UMaterialEditingLibrary::GetMaterialInstanceStaticSwitchParameterValue(MI, Name, EMaterialParameterAssociation::GlobalParameter);
	const bool bL = UMaterialEditingLibrary::GetMaterialInstanceStaticSwitchParameterValue(MI, Name, EMaterialParameterAssociation::LayerParameter);
	return bG || bL;
}

static float ReadEffectiveScalar(UMaterialInstanceConstant* MI, const FName Name, float Fallback = 0.0f)
{
	if (!MI) return Fallback;
	float ValL = 0.0f;
	if (MI->GetScalarParameterValue(FMaterialParameterInfo(Name, EMaterialParameterAssociation::LayerParameter, 0), ValL) && FMath::Abs(ValL) > 1e-8f)
	{
		return ValL;
	}
	float ValG = 0.0f;
	if (MI->GetScalarParameterValue(FMaterialParameterInfo(Name, EMaterialParameterAssociation::GlobalParameter), ValG) && FMath::Abs(ValG) > 1e-8f)
	{
		return ValG;
	}
	return (MI->GetScalarParameterValue(FMaterialParameterInfo(Name, EMaterialParameterAssociation::LayerParameter, 0), ValL))
		? ValL
		: (MI->GetScalarParameterValue(FMaterialParameterInfo(Name, EMaterialParameterAssociation::GlobalParameter), ValG) ? ValG : Fallback);
}

static FVector3f ReadEffectiveVector(UMaterialInstanceConstant* MI, const FName Name, bool& bFound)
{
	bFound = false;
	if (!MI) return FVector3f::ZeroVector;
	FLinearColor ValL = FLinearColor::Black;
	const bool bHasL = MI->GetVectorParameterValue(FMaterialParameterInfo(Name, EMaterialParameterAssociation::LayerParameter, 0), ValL);
	if (bHasL && (FMath::Abs(ValL.R) > 1e-8f || FMath::Abs(ValL.G) > 1e-8f || FMath::Abs(ValL.B) > 1e-8f))
	{
		bFound = true;
		return FVector3f(ValL.R, ValL.G, ValL.B);
	}
	FLinearColor ValG = FLinearColor::Black;
	const bool bHasG = MI->GetVectorParameterValue(FMaterialParameterInfo(Name, EMaterialParameterAssociation::GlobalParameter), ValG);
	if (bHasG && (FMath::Abs(ValG.R) > 1e-8f || FMath::Abs(ValG.G) > 1e-8f || FMath::Abs(ValG.B) > 1e-8f))
	{
		bFound = true;
		return FVector3f(ValG.R, ValG.G, ValG.B);
	}
	if (bHasL) { bFound = true; return FVector3f(ValL.R, ValL.G, ValL.B); }
	if (bHasG) { bFound = true; return FVector3f(ValG.R, ValG.G, ValG.B); }
	return FVector3f::ZeroVector;
}

static UTexture2D* ReadEffectiveTexture(UMaterialInstanceConstant* MI, const FName Name)
{
	if (!MI) return nullptr;
	UTexture* Tex = nullptr;
	if (MI->GetTextureParameterValue(FMaterialParameterInfo(Name, EMaterialParameterAssociation::LayerParameter, 0), Tex))
	{
		if (UTexture2D* T2D = Cast<UTexture2D>(Tex))
		{
			if (!T2D->GetPathName().Contains(TEXT("DefaultTexture")) && !T2D->GetPathName().Contains(TEXT("Tex_PlaceHolder")))
			{
				return T2D;
			}
		}
	}
	Tex = nullptr;
	if (MI->GetTextureParameterValue(FMaterialParameterInfo(Name, EMaterialParameterAssociation::GlobalParameter), Tex))
	{
		if (UTexture2D* T2D = Cast<UTexture2D>(Tex))
		{
			if (!T2D->GetPathName().Contains(TEXT("DefaultTexture")) && !T2D->GetPathName().Contains(TEXT("Tex_PlaceHolder")))
			{
				return T2D;
			}
		}
	}
	return nullptr;
}

static FString ResolveAnimLabelForFrame(const UMassBattleATTDataAsset* Att, int32 Frame)
{
	if (!Att) return FString::Printf(TEXT("frame_%d"), Frame);
	for (int32 i = 0; i < Att->Animations.Num(); ++i)
	{
		if (Frame >= Att->Animations[i].StartFrame && Frame <= Att->Animations[i].EndFrame)
		{
			FString SeqName = Att->AnimSequences.IsValidIndex(i) && Att->AnimSequences[i].AnimSequence
				? Att->AnimSequences[i].AnimSequence->GetName()
				: FString::Printf(TEXT("Anim%d"), i);
			return FString::Printf(TEXT("%s[%d..%d]@%d"), *SeqName, Att->Animations[i].StartFrame, Att->Animations[i].EndFrame, Frame);
		}
	}
	return FString::Printf(TEXT("unmapped_frame_%d"), Frame);
}

struct FAuditStats
{
	int32 UnitsWithBoneCS = 0;
	int32 UnitsWithRenderData = 0;
	int32 UnitsMissingRenderData = 0;
	int32 SimulatedBoneSections = 0;
	int32 SimulatedVertSections = 0;
	int32 SkippedNonVatSections = 0;
	int32 SkippedNoTexSections = 0;
};

static TSharedPtr<FJsonObject> AuditUnitRuntimeVatSkinning(
	UMassBattleAgentConfigDataAsset* Unit,
	const TMap<FString, UMassBattleATTDataAsset*>& AttByTex,
	const TMap<FString, UMassBattleATTDataAsset*>& AttByMesh,
	TMap<FString, FTextureSourceView>& TexCache,
	FAuditStats& Stats)
{
	if (!Unit) return nullptr;
	UClass* RendererClass = Unit->Visualize.RendererClass.LoadSynchronous();
	if (!RendererClass) return nullptr;
	const AMassBattleAgentRenderer* RCDO = RendererClass->GetDefaultObject<AMassBattleAgentRenderer>();
	if (!RCDO) return nullptr;
	UStaticMesh* AgentMesh = RCDO->AgentMesh.Get();
	if (!AgentMesh) return nullptr;

	TArray<TSharedPtr<FJsonValue>> Issues;
	const FString UnitName = Unit->GetName();
	const FString RendererName = RendererClass->GetName();
	const bool bIsBakedRenderer = RendererName.Contains(TEXT("_BakedScaleRenderer"));
	const UMassBattleATTDataAsset* BoneAtt = RCDO->BoneAnimDataAsset.Get();
	if (BoneAtt)
	{
		++Stats.UnitsWithBoneCS;
	}

	auto GetTexView = [&TexCache](UTexture2D* Tex) -> const FTextureSourceView*
	{
		if (!Tex) return nullptr;
		const FString Key = Tex->GetPathName();
		if (const FTextureSourceView* Found = TexCache.Find(Key))
		{
			return Found->bValid ? Found : nullptr;
		}
		FTextureSourceView& Added = TexCache.Add(Key);
		Added.Load(Tex);
		return Added.bValid ? &Added : nullptr;
	};

	const UMassBattleATTDataAsset* ResolvedUnitAtt = BoneAtt;
	if (!ResolvedUnitAtt)
	{
		if (UMassBattleATTDataAsset* const* F = AttByMesh.Find(AgentMesh->GetPathName()))
		{
			ResolvedUnitAtt = *F;
		}
	}
	bool bCheckedUnitAnimFrames = false;
	bool bCheckedUnitAnimTexHeight = false;
	auto CheckUnitAnimData = [&](const UMassBattleATTDataAsset* RefAtt, int32 RefNumFrames, const FTextureSourceView* RefPosView, int32 RefRPF, int32 FrameOffset)
	{
		const bool bCheckFrames = !bCheckedUnitAnimFrames && RefNumFrames > 0;
		const bool bCheckTexH = !bCheckedUnitAnimTexHeight && RefPosView != nullptr && RefRPF > 0;
		if (!bCheckFrames && !bCheckTexH) return;
		if (bCheckFrames) bCheckedUnitAnimFrames = true;
		if (bCheckTexH) bCheckedUnitAnimTexHeight = true;

		const int32 TexMaxFrames = bCheckTexH ? FMath::Max(0, (RefPosView->Height / RefRPF) - FrameOffset) : MAX_int32;
		const FAnimsData& AnimsData = Unit->AnimShared.AnimData;
		const TPair<const TCHAR*, const FAnimData*> Buckets[] = {
			{ TEXT("IdleAnimData"), &AnimsData.IdleAnimData },
			{ TEXT("MoveAnimData"), &AnimsData.MoveAnimData },
			{ TEXT("FallAnimData"), &AnimsData.FallAnimData },
			{ TEXT("AppearAnimData"), &AnimsData.AppearAnimData },
			{ TEXT("AttackAnimData"), &AnimsData.AttackAnimData },
			{ TEXT("HitAnimData"), &AnimsData.HitAnimData },
			{ TEXT("DeathAnimData"), &AnimsData.DeathAnimData },
			{ TEXT("OtherAnimData"), &AnimsData.OtherAnimData }
		};
		for (const auto& BucketPair : Buckets)
		{
			for (int32 Slot = 0; Slot < AnimationHelpers::SlotsPerBucket; ++Slot)
			{
				const FVector4f Vec = AnimationHelpers::GetDataFromIndex(*BucketPair.Value, Slot);
				if (Vec.X < 0.0f || (Vec.X == 0.0f && Vec.Y == 0.0f && Vec.Z == 0.0f && Vec.W == 0.0f))
				{
					continue;
				}
				const int32 StartF = FMath::RoundToInt(Vec.Z);
				const int32 EndF = FMath::RoundToInt(Vec.W);
				const bool bFrameOob = (Vec.W < Vec.Z || StartF < 0 || (bCheckFrames && EndF >= RefNumFrames));
				const bool bTexOob = (bCheckTexH && EndF >= TexMaxFrames);
				if (bFrameOob || bTexOob)
				{
					AddIssue(Issues, TEXT("error"), TEXT("unit_animdata_oob"),
						FString::Printf(TEXT("%s.Anim%d range [%d, %d] invalid vs NumFrames=%d TexMaxFrames=%d (ATT=%s)"),
							BucketPair.Key, Slot, StartF, EndF, RefNumFrames, TexMaxFrames,
							RefAtt ? *RefAtt->GetName() : TEXT("mat")),
						TEXT("unit_asset"));
				}
			}
		}
	};

	// --- Check A: Niagara MeshRenderer OverrideMaterials & LOD section counts ---
	if (UNiagaraSystem* NS = RCDO->NiagaraSystemAsset.Get())
	{
		TSet<FName> PushedUserParams;
		if (BoneAtt)
		{
			const FName VarBase = RCDO->BoneMaterialVariableName;
			PushedUserParams.Add(FName(*FString::Printf(TEXT("User.%s"), *VarBase.ToString())));
			for (const FMassBattleBoneRendererMaterials& Entry : RCDO->BoneRendererMaterials)
			{
				if (Entry.bStaticMaterials || Entry.BoneStreamIndex != 0)
				{
					continue;
				}
				for (int32 SecIdx = 0; SecIdx < Entry.SectionMaterials.Num(); ++SecIdx)
				{
					if (!Entry.SectionMaterials[SecIdx]) continue;
					const FName Param = Entry.SectionParams.IsValidIndex(SecIdx)
						? Entry.SectionParams[SecIdx]
						: FMassBattleBoneParamName::Make(VarBase, Entry.PartIndex, Entry.VersionIndex, SecIdx);
					const FString ParamStr = Param.ToString();
					PushedUserParams.Add(ParamStr.StartsWith(TEXT("User.")) ? Param : FName(*FString::Printf(TEXT("User.%s"), *ParamStr)));
				}
			}
		}

		const FBoxSphereBounds AgentBounds = AgentMesh->GetBounds();
		const float AgentRadius = FMath::Max(1.0f, static_cast<float>(AgentBounds.SphereRadius));

		for (const FNiagaraEmitterHandle& Handle : NS->GetEmitterHandles())
		{
			if (!Handle.GetIsEnabled()) continue;
			const FVersionedNiagaraEmitterData* Data = Handle.GetEmitterData();
			if (!Data) continue;
			for (UNiagaraRendererProperties* RendererProp : Data->GetRenderers())
			{
				if (!RendererProp || !RendererProp->GetIsEnabled()) continue;
				const UNiagaraMeshRendererProperties* MeshRenderer = Cast<UNiagaraMeshRendererProperties>(RendererProp);
				if (!MeshRenderer) continue;

				int32 NonNullMeshes = 0;
				TArray<FString> MeshNames;
				for (const FNiagaraMeshRendererMeshProperties& MProp : MeshRenderer->Meshes)
				{
					if (MProp.Mesh)
					{
						++NonNullMeshes;
					}
					MeshNames.Add(MProp.Mesh ? MProp.Mesh->GetName() : TEXT("null"));
				}
				if (NonNullMeshes > 1)
				{
					AddIssue(Issues, TEXT("warning"), TEXT("niagara_multiple_meshes"),
						FString::Printf(TEXT("Emitter %s has %d non-null Meshes: [%s]"),
							*Handle.GetName().ToString(), NonNullMeshes, *FString::Join(MeshNames, TEXT(", "))),
						TEXT("niagara"));
				}

				for (int32 MeshIdx = 0; MeshIdx < MeshRenderer->Meshes.Num(); ++MeshIdx)
				{
					const FName MeshBoundParam = MeshRenderer->Meshes[MeshIdx].MeshParameterBinding.ResolvedParameter.GetName();
					UStaticMesh* NMesh = MeshRenderer->Meshes[MeshIdx].Mesh;
					if (MeshBoundParam.IsNone() && NMesh && NMesh != AgentMesh)
					{
						const float NRadius = FMath::Max(1.0f, static_cast<float>(NMesh->GetBounds().SphereRadius));
						if (FMath::Abs(NRadius - AgentRadius) / AgentRadius > 0.2f)
						{
							AddIssue(Issues, TEXT("error"), TEXT("niagara_mesh_mismatch"),
								FString::Printf(TEXT("Emitter %s Mesh[%d]=%s (R=%.1f) unbound & differs from AgentMesh=%s (R=%.1f)"),
									*Handle.GetName().ToString(), MeshIdx, *NMesh->GetName(), NRadius, *AgentMesh->GetName(), AgentRadius),
								TEXT("niagara"));
						}
					}
				}

				if (MeshRenderer->bOverrideMaterials)
				{
					const TArray<FStaticMaterial>& MeshStaticMats = AgentMesh->GetStaticMaterials();
					for (int32 OvrIdx = 0; OvrIdx < MeshRenderer->OverrideMaterials.Num(); ++OvrIdx)
					{
						const FNiagaraMeshMaterialOverride& Ovr = MeshRenderer->OverrideMaterials[OvrIdx];
						const FName BoundParam = Ovr.UserParamBinding.Parameter.GetName();
						const bool bHasBinding = !BoundParam.IsNone();
						UMaterialInterface* ExpMat = Ovr.ExplicitMat;
						const FString ExpBase = (ExpMat && ExpMat->GetBaseMaterial()) ? ExpMat->GetBaseMaterial()->GetPathName() : FString();

						if (BoneAtt)
						{
							if (bHasBinding && !PushedUserParams.Contains(BoundParam))
							{
								AddIssue(Issues, TEXT("error"), TEXT("niagara_unpushed_bone_override"),
									FString::Printf(TEXT("Emitter %s OverrideMaterials[%d] binds %s which is NOT pushed by BoneRendererMaterials (explicit=%s)"),
										*Handle.GetName().ToString(), OvrIdx, *BoundParam.ToString(), ExpMat ? *ExpMat->GetName() : TEXT("null")),
									TEXT("niagara"));
							}
							else if (!bHasBinding && ExpBase.Contains(TEXT("M_VATMaster_CS")))
							{
								AddIssue(Issues, TEXT("error"), TEXT("niagara_cs_override_no_binding"),
									FString::Printf(TEXT("Emitter %s OverrideMaterials[%d] uses M_VATMaster_CS (%s) with NO UserParamBinding"),
										*Handle.GetName().ToString(), OvrIdx, ExpMat ? *ExpMat->GetName() : TEXT("null")),
									TEXT("niagara"));
							}
						}
						else if (!bHasBinding && ExpMat && MeshStaticMats.IsValidIndex(OvrIdx))
						{
							UMaterialInterface* SlotMat = MeshStaticMats[OvrIdx].MaterialInterface;
							if (SlotMat && ExpMat != SlotMat)
							{
								AddIssue(Issues, TEXT("warning"), TEXT("niagara_explicit_mat_differs"),
									FString::Printf(TEXT("Emitter %s OverrideMaterials[%d] ExplicitMat=%s differs from AgentMesh slot=%s"),
										*Handle.GetName().ToString(), OvrIdx, *ExpMat->GetName(), *SlotMat->GetName()),
									TEXT("niagara"));
							}
						}
						if (!bHasBinding && bIsBakedRenderer && ExpMat && !ExpMat->GetName().Contains(TEXT("_BakedScaleMaterial")))
						{
							if (UMaterialInstanceConstant* ExpMIC = Cast<UMaterialInstanceConstant>(ExpMat))
							{
								if (ReadEffectiveSwitch(ExpMIC, TEXT("UseVAT")))
								{
									AddIssue(Issues, TEXT("error"), TEXT("niagara_unscaled_explicit_mat"),
										FString::Printf(TEXT("Emitter %s OverrideMaterials[%d] ExplicitMat=%s is unbaked VAT material on BakedScaleRenderer"),
											*Handle.GetName().ToString(), OvrIdx, *ExpMat->GetName()),
										TEXT("niagara"));
								}
							}
						}
					}
				}
			}
		}

		if (BoneAtt && AgentMesh->GetNumLODs() > 1 && RCDO->BoneRendererMaterials.Num() > 0)
		{
			const int32 StaticMatCount = AgentMesh->GetStaticMaterials().Num();
			int32 PushedSections = 0;
			for (const FMassBattleBoneRendererMaterials& Entry : RCDO->BoneRendererMaterials)
			{
				if (!Entry.bStaticMaterials && Entry.BoneStreamIndex == 0)
				{
					PushedSections += Entry.SectionMaterials.Num();
				}
			}
			if (PushedSections < StaticMatCount)
			{
				AddIssue(Issues, TEXT("error"), TEXT("cs_lod_section_count_mismatch"),
					FString::Printf(TEXT("AgentMesh has %d LODs / %d StaticMaterials, but BoneRendererMaterials only covers %d sections"),
						AgentMesh->GetNumLODs(), StaticMatCount, PushedSections),
					TEXT("niagara"));
			}
		}
	}

	// --- Checks B & C: Raw Texture Pixels + CPU GPU-Skinning across EVERY LOD & EVERY Frame ---
	if (ResolvedUnitAtt)
	{
		CheckUnitAnimData(ResolvedUnitAtt, ResolvedUnitAtt->NumFrames, nullptr, 0, 0);
	}

	const FStaticMeshRenderData* RenderData = AgentMesh->GetRenderData();
	const bool bHasRenderData = (RenderData != nullptr && RenderData->LODResources.Num() > 0);
	if (bHasRenderData)
	{
		++Stats.UnitsWithRenderData;
	}
	else
	{
		++Stats.UnitsMissingRenderData;
		AddIssue(Issues, TEXT("error"), TEXT("missing_render_data"),
			FString::Printf(TEXT("AgentMesh %s has no CPU RenderData/LODResources"), *AgentMesh->GetName()),
			TEXT("static_mesh"));
	}

	const FBoxSphereBounds MeshBounds = AgentMesh->GetBounds();
	const float MeshRadius = FMath::Max(1.0f, static_cast<float>(MeshBounds.SphereRadius));
	const float ExplodeThreshold = FMath::Max(MeshRadius * 5.0f, 350.0f);

	TMap<int32, UMaterialInstanceConstant*> PushedSectionMICs;
	if (BoneAtt)
	{
		for (const FMassBattleBoneRendererMaterials& BEntry : RCDO->BoneRendererMaterials)
		{
			if (BEntry.bStaticMaterials || BEntry.BoneStreamIndex != 0) continue;
			for (int32 SecIdx = 0; SecIdx < BEntry.SectionMaterials.Num(); ++SecIdx)
			{
				if (UMaterialInstanceConstant* BMI = Cast<UMaterialInstanceConstant>(BEntry.SectionMaterials[SecIdx]))
				{
					PushedSectionMICs.Add(SecIdx, BMI);
				}
			}
		}
	}

	TSet<FString> CheckedTextures;
	const TArray<FStaticMaterial>& StaticMats = AgentMesh->GetStaticMaterials();

	if (bHasRenderData)
	{
		for (int32 LodIdx = 0; LodIdx < RenderData->LODResources.Num(); ++LodIdx)
		{
			const FStaticMeshLODResources& LOD = RenderData->LODResources[LodIdx];
			const int32 NumVerts = LOD.VertexBuffers.PositionVertexBuffer.GetNumVertices();
			const int32 NumUVs = LOD.VertexBuffers.StaticMeshVertexBuffer.GetNumTexCoords();
			if (NumVerts <= 0) continue;

			TSet<int32> SeenMatIndices;
			for (const FStaticMeshSection& Sec : LOD.Sections)
			{
				if (SeenMatIndices.Contains(Sec.MaterialIndex)) continue;
				SeenMatIndices.Add(Sec.MaterialIndex);

				UMaterialInstanceConstant* PushedMI = PushedSectionMICs.FindRef(Sec.MaterialIndex);
				UMaterialInterface* MatIface = StaticMats.IsValidIndex(Sec.MaterialIndex) ? StaticMats[Sec.MaterialIndex].MaterialInterface : nullptr;
				UMaterialInstanceConstant* MI = PushedMI ? PushedMI : Cast<UMaterialInstanceConstant>(MatIface);
				if (!MI)
				{
					++Stats.SkippedNonVatSections;
					continue;
				}

				const FString BaseName = MI->GetBaseMaterial() ? MI->GetBaseMaterial()->GetName() : FString();
				const bool bUseVAT = ReadEffectiveSwitch(MI, TEXT("UseVAT"));
				const bool bBoneModeSwitch = ReadEffectiveSwitch(MI, MassBattleATTParamNames::BoneMode);
				const bool bVertModeSwitch = ReadEffectiveSwitch(MI, MassBattleATTParamNames::VertMode);
				const bool bIsCSMat = BaseName.Contains(TEXT("M_VATMaster_CS")) || (BoneAtt != nullptr);
				const bool bArticulatedOrTurret = BaseName.Contains(TEXT("M_TankLine_ArticulatedSurface")) || BaseName.Contains(TEXT("M_MBST_VATSingleTurret"));

				UTexture2D* BonePosTex = ReadEffectiveTexture(MI, MassBattleATTParamNames::BonePositionTexture);
				UTexture2D* BoneRotTex = ReadEffectiveTexture(MI, MassBattleATTParamNames::BoneRotationTexture);
				UTexture2D* BoneWTex = ReadEffectiveTexture(MI, MassBattleATTParamNames::BoneWeightsTexture);
				UTexture2D* VertPosTex = ReadEffectiveTexture(MI, MassBattleATTParamNames::VertexPositionTexture);
				if (!VertPosTex) VertPosTex = ReadEffectiveTexture(MI, TEXT("VertexPositionTexture"));

				const bool bHasAnyVatTex = (BonePosTex != nullptr) || (VertPosTex != nullptr) || (BoneAtt != nullptr);
				if (bArticulatedOrTurret && !BonePosTex && !VertPosTex)
				{
					if (bUseVAT)
					{
						bool bTmpHasSize = false;
						const FVector3f TmpSize = ReadEffectiveVector(MI, MassBattleATTParamNames::SizeBBox, bTmpHasSize);
						AddIssue(Issues, TEXT("error"), TEXT("static_usevat_enabled_no_tex"),
							FString::Printf(TEXT("LOD%d sec%d (%s, base=%s) has UseVAT=true with no VAT position texture (SizeBBox=(%.3f,%.3f,%.3f))"),
								LodIdx, Sec.MaterialIndex, *MI->GetName(), *BaseName, TmpSize.X, TmpSize.Y, TmpSize.Z),
							TEXT("material"));
					}
					++Stats.SkippedNoTexSections;
					continue;
				}
				if (!bUseVAT && !bIsCSMat)
				{
					++Stats.SkippedNonVatSections;
					continue;
				}
				if (!bHasAnyVatTex)
				{
					if (bUseVAT)
					{
						AddIssue(Issues, TEXT("error"), TEXT("static_usevat_enabled_no_tex"),
							FString::Printf(TEXT("LOD%d sec%d (%s, base=%s) has UseVAT=true with no VAT position texture"),
								LodIdx, Sec.MaterialIndex, *MI->GetName(), *BaseName),
							TEXT("material"));
					}
					++Stats.SkippedNoTexSections;
					continue;
				}

				const bool bBoneMode = bBoneModeSwitch || bIsCSMat;

				const UMassBattleATTDataAsset* Att = BoneAtt;
				if (!Att && BonePosTex)
				{
					if (UMassBattleATTDataAsset* const* F = AttByTex.Find(BonePosTex->GetPathName())) Att = *F;
				}
				if (!Att && VertPosTex)
				{
					if (UMassBattleATTDataAsset* const* F = AttByTex.Find(VertPosTex->GetPathName())) Att = *F;
				}
				if (!Att)
				{
					Att = ResolvedUnitAtt;
				}

				bool bHasMin = false, bHasSize = false;
				const FVector3f MinBBox = ReadEffectiveVector(MI, MassBattleATTParamNames::MinBBox, bHasMin);
				const FVector3f SizeBBox = ReadEffectiveVector(MI, MassBattleATTParamNames::SizeBBox, bHasSize);

				if (bUseVAT && !bIsCSMat && (!bHasSize || SizeBBox.GetAbsMax() < 1e-5f))
				{
					AddIssue(Issues, TEXT("error"), TEXT("usevat_zero_sizebbox"),
						FString::Printf(TEXT("LOD%d sec%d (%s) has UseVAT=true with zero/missing SizeBBox"),
							LodIdx, Sec.MaterialIndex, *MI->GetName()),
						TEXT("material"));
				}

				if (bIsBakedRenderer && bHasSize && SizeBBox.GetAbsMax() > MeshRadius * 12.0f)
				{
					AddIssue(Issues, TEXT("warning"), TEXT("baked_sizebbox_oversized"),
						FString::Printf(TEXT("LOD%d sec%d (%s) has SizeBBox max=%.1f vs MeshRadius=%.1f on BakedScaleRenderer"),
							LodIdx, Sec.MaterialIndex, *MI->GetName(), SizeBBox.GetAbsMax(), MeshRadius),
						TEXT("material"));
				}

				int32 UVChan = 1;
				if (ReadEffectiveSwitch(MI, MassBattleATTParamNames::UseUV0)) UVChan = 0;
				else if (ReadEffectiveSwitch(MI, MassBattleATTParamNames::UseUV1)) UVChan = 1;
				else if (ReadEffectiveSwitch(MI, MassBattleATTParamNames::UseUV2)) UVChan = 2;
				else if (ReadEffectiveSwitch(MI, MassBattleATTParamNames::UseUV3)) UVChan = 3;
				else if (Att) UVChan = Att->UVChannel;

				if (UVChan >= NumUVs)
				{
					AddIssue(Issues, TEXT("error"), TEXT("lod_missing_uv_channel"),
						FString::Printf(TEXT("LOD%d (%s) needs UV%d but mesh only has %d UV channels"),
							LodIdx, *MI->GetName(), UVChan, NumUVs),
						TEXT("static_mesh"));
					continue;
				}

				const int32 NumFrames = Att ? Att->NumFrames : FMath::RoundToInt(ReadEffectiveScalar(MI, TEXT("NumFrames"), 1.0f));
				if (NumFrames <= 0)
				{
					++Stats.SkippedNoTexSections;
					continue;
				}

				if (bBoneMode)
				{
					if (!BonePosTex && Att) BonePosTex = Att->BonePositionTexture.LoadSynchronous();
					if (!BoneRotTex && Att) BoneRotTex = Att->BoneRotationTexture.LoadSynchronous();
					if (!BoneWTex && Att) BoneWTex = Att->BoneWeightTexture.LoadSynchronous();

					const FTextureSourceView* PosView = GetTexView(BonePosTex);
					const FTextureSourceView* RotView = GetTexView(BoneRotTex);
					const FTextureSourceView* WView = GetTexView(BoneWTex);
					if (!PosView || !RotView || !WView)
					{
						AddIssue(Issues, TEXT("error"), TEXT("bone_tex_unreadable"),
							FString::Printf(TEXT("LOD%d (%s) missing readable BonePos/Rot/Weights textures"), LodIdx, *MI->GetName()),
							TEXT("textures"));
						continue;
					}

					const int32 MatNumBones = FMath::RoundToInt(ReadEffectiveScalar(MI, MassBattleATTParamNames::NumBones, 0.0f));
					const int32 MatBoneRPF = FMath::RoundToInt(ReadEffectiveScalar(MI, MassBattleATTParamNames::RowsPerFrame, 0.0f));
					if (Att)
					{
						if (Att->NumBones > 1 && MatNumBones != Att->NumBones)
						{
							AddIssue(Issues, TEXT("error"), TEXT("mi_att_numbones_mismatch"),
								FString::Printf(TEXT("LOD%d sec%d (%s) MI NumBones=%d != ATT %s NumBones=%d"),
									LodIdx, Sec.MaterialIndex, *MI->GetName(), MatNumBones, *Att->GetName(), Att->NumBones),
								TEXT("material"));
						}
						if (Att->BoneRowsPerFrame > 0 && MatBoneRPF > 0 && MatBoneRPF != Att->BoneRowsPerFrame)
						{
							AddIssue(Issues, TEXT("error"), TEXT("mi_att_rpf_mismatch"),
								FString::Printf(TEXT("LOD%d sec%d (%s) MI RowsPerFrame=%d != ATT %s BoneRowsPerFrame=%d"),
									LodIdx, Sec.MaterialIndex, *MI->GetName(), MatBoneRPF, *Att->GetName(), Att->BoneRowsPerFrame),
								TEXT("material"));
						}
					}
					const int32 NumBones = FMath::Max(1, MatNumBones > 0 ? MatNumBones : (Att ? Att->NumBones : 1));
					const int32 BoneRPF = FMath::Max(1, MatBoneRPF > 0 ? MatBoneRPF : (Att ? Att->BoneRowsPerFrame : 1));
					const int32 WeightRPF = FMath::Max(1, FMath::RoundToInt(ReadEffectiveScalar(MI, MassBattleATTParamNames::BoneWeightRowsPerFrame, Att ? static_cast<float>(Att->BoneWeightRowsPerFrame) : 1.0f)));
					const int32 NumInf = ReadEffectiveSwitch(MI, MassBattleATTParamNames::UseFourInfluences) ? 4
						: (ReadEffectiveSwitch(MI, MassBattleATTParamNames::UseTwoInfluences) ? 2 : 1);

					CheckUnitAnimData(Att, NumFrames, PosView, BoneRPF, 1);
					++Stats.SimulatedBoneSections;

					if (BonePosTex && !CheckedTextures.Contains(BonePosTex->GetPathName()))
					{
						CheckedTextures.Add(BonePosTex->GetPathName());
						int32 NanCnt = 0, OorCnt = 0;
						for (int32 y = 0; y < PosView->Height; ++y)
						{
							for (int32 x = 0; x < PosView->Width; ++x)
							{
								const FVector4f P = PosView->Sample(x, y);
								if (!IsFinite4(P)) { ++NanCnt; }
								else if (P.X < -0.05f || P.X > 1.05f || P.Y < -0.05f || P.Y > 1.05f || P.Z < -0.05f || P.Z > 1.05f) { ++OorCnt; }
							}
						}
						if (NanCnt > 0) AddIssue(Issues, TEXT("error"), TEXT("tex_nan_inf"), FString::Printf(TEXT("BonePos %s has %d NaN/Inf pixels"), *BonePosTex->GetName(), NanCnt), TEXT("textures"));
						if (OorCnt > 0) AddIssue(Issues, TEXT("error"), TEXT("pos_tex_out_of_range"), FString::Printf(TEXT("BonePos %s has %d out-of-range RGB pixels"), *BonePosTex->GetName(), OorCnt), TEXT("textures"));
					}
					if (BoneRotTex && !CheckedTextures.Contains(BoneRotTex->GetPathName()))
					{
						CheckedTextures.Add(BoneRotTex->GetPathName());
						int32 NanCnt = 0, ZeroAxisAny = 0, ZeroAxisNonZeroAngle = 0;
						for (int32 y = 0; y < RotView->Height; ++y)
						{
							for (int32 x = 0; x < RotView->Width; ++x)
							{
								const FVector4f R = RotView->Sample(x, y);
								if (!IsFinite4(R)) { ++NanCnt; continue; }
								const FVector3f Ax(R.X * 2.0f - 1.0f, R.Y * 2.0f - 1.0f, R.Z * 2.0f - 1.0f);
								if (Ax.SizeSquared() < 1e-6f)
								{
									++ZeroAxisAny;
									if (R.W > 0.002f)
									{
										++ZeroAxisNonZeroAngle;
									}
								}
							}
						}
						if (NanCnt > 0) AddIssue(Issues, TEXT("error"), TEXT("tex_nan_inf"), FString::Printf(TEXT("BoneRot %s has %d NaN/Inf pixels"), *BoneRotTex->GetName(), NanCnt), TEXT("textures"));
						if (ZeroAxisNonZeroAngle > 0) AddIssue(Issues, TEXT("error"), TEXT("rot_zero_axis_nonzero_angle"), FString::Printf(TEXT("BoneRot %s has %d zero-axis pixels with non-zero angle"), *BoneRotTex->GetName(), ZeroAxisNonZeroAngle), TEXT("textures"));
						if (ZeroAxisAny > ZeroAxisNonZeroAngle)
						{
							AddIssue(Issues, TEXT("warning"), TEXT("rot_zero_axis_nan_risk"),
								FString::Printf(TEXT("BoneRot %s has %d zero-axis pixels with ~0 angle (unguarded HLSL normalize risk)"), *BoneRotTex->GetName(), ZeroAxisAny - ZeroAxisNonZeroAngle),
								TEXT("textures"));
						}
					}

					TArray<FVector3f> RefPos;
					RefPos.SetNumUninitialized(NumBones);
					for (int32 b = 0; b < NumBones; ++b)
					{
						const int32 Tx = b % PosView->Width;
						const int32 Ty = b / PosView->Width;
						const FVector4f Enc = PosView->Sample(Tx, Ty);
						RefPos[b] = FVector3f(Enc.X * SizeBBox.X + MinBBox.X, Enc.Y * SizeBBox.Y + MinBBox.Y, Enc.Z * SizeBBox.Z + MinBBox.Z);
					}

					bool bAllAlphaOne = true;
					for (int32 b = 0; b < NumBones; ++b)
					{
						const FVector4f Enc = PosView->Sample(b % PosView->Width, b / PosView->Width);
						if (FMath::Abs(Enc.W - 1.0f) > 0.02f) { bAllAlphaOne = false; break; }
					}

					const int32 SecStart = Sec.MinVertexIndex;
					const int32 SecEnd = FMath::Min<int32>(Sec.MaxVertexIndex + 1, NumVerts);
					const int32 SecVertCount = FMath::Max(0, SecEnd - SecStart);
					const int32 Stride = 1;

					struct FVertSample { FVector3f Pos; int32 Bones[4]; float Weights[4]; int32 ActiveInf; };
					TArray<FVertSample> Samples;
					Samples.Reserve(SecVertCount);
					int32 OobBoneCount = 0, ZeroWeightCount = 0;
					const float WeightRowVStep = static_cast<float>(WeightRPF) / static_cast<float>(WView->Height);

					for (int32 v = SecStart; v < SecEnd; v += Stride)
					{
						const FVector3f VPos = LOD.VertexBuffers.PositionVertexBuffer.VertexPosition(v);
						const FVector2f UV = LOD.VertexBuffers.StaticMeshVertexBuffer.GetVertexUV(v, UVChan);
						const FVector4f IdxF4 = WView->SampleUV(UV.X, UV.Y);
						const FVector4f WgtF4 = WView->SampleUV(UV.X, UV.Y + WeightRowVStep);

						FVertSample S;
						S.Pos = VPos;
						S.ActiveInf = 0;
						float WSum = 0.0f;
						const float IdxArr[4] = { IdxF4.X, IdxF4.Y, IdxF4.Z, IdxF4.W };
						const float WgtArr[4] = { WgtF4.X, WgtF4.Y, WgtF4.Z, WgtF4.W };
						for (int32 k = 0; k < NumInf; ++k)
						{
							if (WgtArr[k] <= 1e-4f) continue;
							const int32 Bi = FMath::RoundToInt(IdxArr[k] * NumBones);
							if (Bi < 0 || Bi >= NumBones)
							{
								++OobBoneCount;
								continue;
							}
							S.Bones[S.ActiveInf] = Bi;
							S.Weights[S.ActiveInf] = WgtArr[k];
							WSum += WgtArr[k];
							++S.ActiveInf;
						}
						if (WSum < 1e-4f)
						{
							++ZeroWeightCount;
							continue;
						}
						for (int32 k = 0; k < S.ActiveInf; ++k) S.Weights[k] /= WSum;
						Samples.Add(S);
					}

					if (OobBoneCount > 0)
					{
						AddIssue(Issues, TEXT("error"), TEXT("bone_index_oob"),
							FString::Printf(TEXT("LOD%d sec%d (%s) had %d out-of-bounds bone indices (NumBones=%d)"),
								LodIdx, Sec.MaterialIndex, *MI->GetName(), OobBoneCount, NumBones),
							TEXT("skinning"));
					}
					if (ZeroWeightCount > 0 && Samples.Num() > 0 && ZeroWeightCount > Samples.Num() / 4)
					{
						AddIssue(Issues, TEXT("error"), TEXT("zero_weight_vertices"),
							FString::Printf(TEXT("LOD%d sec%d (%s) had %d zero-weight vertices (likely wrong BoneWeightsTexture/UV for this LOD)"),
								LodIdx, Sec.MaterialIndex, *MI->GetName(), ZeroWeightCount),
							TEXT("skinning"));
					}

					float WorstDist = 0.0f;
					int32 WorstFrame = -1;
					int32 WorstBone = -1;
					float WorstScale = 1.0f;
					float WorstMinScale = 1.0f;
					float WorstMaxScale = 1.0f;
					int32 ExtremeScaleFrame = -1;
					int32 ExtremeScaleBone = -1;
					bool bFoundNaN = false;
					int32 NaNFrame = -1;

					TArray<FVector3f> FrameAnimPos;
					TArray<FVector3f> FrameAxis;
					TArray<float> FrameAngle;
					TArray<float> FrameScale;
					FrameAnimPos.SetNumUninitialized(NumBones);
					FrameAxis.SetNumUninitialized(NumBones);
					FrameAngle.SetNumUninitialized(NumBones);
					FrameScale.SetNumUninitialized(NumBones);

					for (int32 F = 0; F < NumFrames; ++F)
					{
						const int32 BaseTexel = (F + 1) * BoneRPF * PosView->Width;
						for (int32 b = 0; b < NumBones; ++b)
						{
							const int32 T = BaseTexel + b;
							const FVector4f PEnc = PosView->Sample(T % PosView->Width, T / PosView->Width);
							const FVector4f REnc = RotView->Sample(T % RotView->Width, T / RotView->Width);
							FrameAnimPos[b] = FVector3f(PEnc.X * SizeBBox.X + MinBBox.X, PEnc.Y * SizeBBox.Y + MinBBox.Y, PEnc.Z * SizeBBox.Z + MinBBox.Z);
							FrameAxis[b] = FVector3f(REnc.X * 2.0f - 1.0f, REnc.Y * 2.0f - 1.0f, REnc.Z * 2.0f - 1.0f);
							FrameAngle[b] = REnc.W;
							const float Sc = bAllAlphaOne ? 1.0f : FMath::Pow(2.0f, 4.0f * (PEnc.W - 0.5f));
							FrameScale[b] = Sc;
							if (!bAllAlphaOne)
							{
								if (Sc > WorstMaxScale) { WorstMaxScale = Sc; ExtremeScaleFrame = F; ExtremeScaleBone = b; }
								if (Sc < WorstMinScale) { WorstMinScale = Sc; ExtremeScaleFrame = F; ExtremeScaleBone = b; }
							}
						}

						for (const FVertSample& S : Samples)
						{
							FVector3f OutPos = FVector3f::ZeroVector;
							for (int32 k = 0; k < S.ActiveInf; ++k)
							{
								const int32 Bi = S.Bones[k];
								const FVector3f Local = S.Pos - RefPos[Bi];
								const FVector3f Rot = RotateAxisAngleCpu(Local, FrameAxis[Bi], FrameAngle[Bi]);
								const FVector3f Skinned = Rot * FrameScale[Bi] + FrameAnimPos[Bi];
								OutPos += Skinned * S.Weights[k];
							}
							if (!IsFinite3(OutPos))
							{
								bFoundNaN = true;
								NaNFrame = F;
								break;
							}
							const float Dist = OutPos.Size();
							if (Dist > WorstDist)
							{
								WorstDist = Dist;
								WorstFrame = F;
								WorstBone = S.ActiveInf > 0 ? S.Bones[0] : -1;
								WorstScale = S.ActiveInf > 0 ? FrameScale[S.Bones[0]] : 1.0f;
							}
						}
						if (bFoundNaN) break;
					}

					if (!bAllAlphaOne && (WorstMaxScale > 3.5f || WorstMinScale < 0.05f))
					{
						AddIssue(Issues, TEXT("warning"), TEXT("extreme_bone_scale"),
							FString::Printf(TEXT("LOD%d sec%d (%s) bone scale out of [0.05, 3.5]: min=%.3f max=%.3f at %s bone=%d"),
								LodIdx, Sec.MaterialIndex, *MI->GetName(), WorstMinScale, WorstMaxScale, *ResolveAnimLabelForFrame(Att, ExtremeScaleFrame), ExtremeScaleBone),
							TEXT("skinning"));
					}

					if (bFoundNaN)
					{
						AddIssue(Issues, TEXT("error"), TEXT("skinned_nan_inf"),
							FString::Printf(TEXT("LOD%d sec%d (%s) produced NaN/Inf at %s"),
								LodIdx, Sec.MaterialIndex, *MI->GetName(), *ResolveAnimLabelForFrame(Att, NaNFrame)),
							TEXT("skinning"));
					}
					else if (WorstDist > ExplodeThreshold)
					{
						AddIssue(Issues, TEXT("error"), TEXT("exploded_vertex"),
							FString::Printf(TEXT("LOD%d sec%d (%s) EXPLODED max_dist=%.1f (mesh_radius=%.1f) at %s bone=%d scale=%.2f"),
								LodIdx, Sec.MaterialIndex, *MI->GetName(), WorstDist, MeshRadius, *ResolveAnimLabelForFrame(Att, WorstFrame), WorstBone, WorstScale),
							TEXT("skinning"));
					}
				}
				else
				{
					if (!VertPosTex && Att) VertPosTex = Att->VertexPositionTexture.LoadSynchronous();
					const FTextureSourceView* PosView = GetTexView(VertPosTex);
					if (!PosView)
					{
						++Stats.SkippedNoTexSections;
						continue;
					}

					const int32 MatVertRPF = FMath::RoundToInt(ReadEffectiveScalar(MI, MassBattleATTParamNames::RowsPerFrame, 0.0f));
					if (Att && Att->VertexRowsPerFrame > 0 && MatVertRPF > 0 && MatVertRPF != Att->VertexRowsPerFrame)
					{
						AddIssue(Issues, TEXT("error"), TEXT("mi_att_rpf_mismatch"),
							FString::Printf(TEXT("LOD%d sec%d (%s) MI RowsPerFrame=%d != ATT %s VertexRowsPerFrame=%d"),
								LodIdx, Sec.MaterialIndex, *MI->GetName(), MatVertRPF, *Att->GetName(), Att->VertexRowsPerFrame),
							TEXT("material"));
					}
					const int32 VertRPF = FMath::Max(1, MatVertRPF > 0 ? MatVertRPF : (Att ? Att->VertexRowsPerFrame : 1));
					CheckUnitAnimData(Att, NumFrames, PosView, VertRPF, 0);
					++Stats.SimulatedVertSections;

					const int32 SecStart = Sec.MinVertexIndex;
					const int32 SecEnd = FMath::Min<int32>(Sec.MaxVertexIndex + 1, NumVerts);
					const int32 Stride = 1;

					float WorstDist = 0.0f;
					int32 WorstFrame = -1;
					bool bFoundNaN = false;
					int32 NaNFrame = -1;

					for (int32 F = 0; F < NumFrames; ++F)
					{
						const float VOffset = static_cast<float>(F * VertRPF) / static_cast<float>(PosView->Height);
						for (int32 v = SecStart; v < SecEnd; v += Stride)
						{
							const FVector3f VPos = LOD.VertexBuffers.PositionVertexBuffer.VertexPosition(v);
							const FVector2f UV = LOD.VertexBuffers.StaticMeshVertexBuffer.GetVertexUV(v, UVChan);
							const FVector4f PEnc = PosView->SampleUV(UV.X, UV.Y + VOffset);
							const FVector3f OutPos = VPos + FVector3f(PEnc.X * SizeBBox.X + MinBBox.X, PEnc.Y * SizeBBox.Y + MinBBox.Y, PEnc.Z * SizeBBox.Z + MinBBox.Z);
							if (!IsFinite3(OutPos))
							{
								bFoundNaN = true;
								NaNFrame = F;
								break;
							}
							const float Dist = OutPos.Size();
							if (Dist > WorstDist)
							{
								WorstDist = Dist;
								WorstFrame = F;
							}
						}
						if (bFoundNaN) break;
					}

					if (bFoundNaN)
					{
						AddIssue(Issues, TEXT("error"), TEXT("skinned_nan_inf"),
							FString::Printf(TEXT("LOD%d sec%d (%s) VertexVAT NaN/Inf at %s"),
								LodIdx, Sec.MaterialIndex, *MI->GetName(), *ResolveAnimLabelForFrame(Att, NaNFrame)),
							TEXT("skinning"));
					}
					else if (WorstDist > ExplodeThreshold)
					{
						AddIssue(Issues, TEXT("error"), TEXT("exploded_vertex"),
							FString::Printf(TEXT("LOD%d sec%d (%s) VertexVAT EXPLODED max_dist=%.1f (mesh_radius=%.1f) at %s"),
								LodIdx, Sec.MaterialIndex, *MI->GetName(), WorstDist, MeshRadius, *ResolveAnimLabelForFrame(Att, WorstFrame)),
							TEXT("skinning"));
					}
				}
			}
		}
	}

	if (Issues.IsEmpty())
	{
		return nullptr;
	}

	TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
	Entry->SetStringField(TEXT("unit"), UnitName);
	Entry->SetStringField(TEXT("unit_path"), Unit->GetPathName());
	Entry->SetNumberField(TEXT("subtype"), Unit->SubType.Index);
	Entry->SetStringField(TEXT("renderer"), RendererName);
	Entry->SetBoolField(TEXT("is_bone_cs"), BoneAtt != nullptr);
	Entry->SetNumberField(TEXT("num_lods"), bHasRenderData ? RenderData->LODResources.Num() : 0);
	Entry->SetArrayField(TEXT("issues"), Issues);
	return Entry;
}

static FString RunAllUnitsVatSkinningAudit(const TSharedPtr<FJsonObject>& Spec)
{
	FAssetRegistryModule& AssetRegistryModule = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
	IAssetRegistry& AR = AssetRegistryModule.Get();

	TMap<FString, UMassBattleATTDataAsset*> AttByTex;
	TMap<FString, UMassBattleATTDataAsset*> AttByMesh;
	{
		FARFilter AttFilter;
		AttFilter.ClassPaths.Add(UMassBattleATTDataAsset::StaticClass()->GetClassPathName());
		AttFilter.PackagePaths.Add(FName(TEXT("/Game/Unit")));
		AttFilter.bRecursivePaths = true;
		TArray<FAssetData> AttAssets;
		AR.GetAssets(AttFilter, AttAssets);
		for (const FAssetData& AD : AttAssets)
		{
			UMassBattleATTDataAsset* Att = Cast<UMassBattleATTDataAsset>(AD.GetAsset());
			if (!Att) continue;
			if (UTexture2D* T = Att->BonePositionTexture.LoadSynchronous()) AttByTex.Add(T->GetPathName(), Att);
			if (UTexture2D* T = Att->VertexPositionTexture.LoadSynchronous()) AttByTex.Add(T->GetPathName(), Att);
			if (UStaticMesh* SM = Att->StaticMesh.LoadSynchronous()) AttByMesh.Add(SM->GetPathName(), Att);
		}
	}

	const FString Query = GetStringField(Spec, TEXT("query"));
	const FString OutputPath = GetStringField(Spec, TEXT("output_path"));

	FARFilter UnitFilter;
	UnitFilter.ClassPaths.Add(UMassBattleAgentConfigDataAsset::StaticClass()->GetClassPathName());
	UnitFilter.PackagePaths.Add(FName(TEXT("/Game/Unit")));
	UnitFilter.bRecursivePaths = true;
	TArray<FAssetData> UnitAssets;
	AR.GetAssets(UnitFilter, UnitAssets);

	TMap<FString, FTextureSourceView> TexCache;
	TArray<TSharedPtr<FJsonValue>> FailedUnits;
	FAuditStats Stats;
	int32 Scanned = 0;

	for (const FAssetData& AD : UnitAssets)
	{
		const FString Name = AD.AssetName.ToString();
		if (Name.StartsWith(TEXT("BP_Source_")) || Name.StartsWith(TEXT("BP_UnitSource_")))
		{
			continue;
		}
		if (!Query.IsEmpty() && !AD.PackageName.ToString().Contains(Query, ESearchCase::IgnoreCase))
		{
			continue;
		}
		UMassBattleAgentConfigDataAsset* Unit = Cast<UMassBattleAgentConfigDataAsset>(AD.GetAsset());
		if (!Unit) continue;
		++Scanned;

		if (TSharedPtr<FJsonObject> FailObj = AuditUnitRuntimeVatSkinning(Unit, AttByTex, AttByMesh, TexCache, Stats))
		{
			FailedUnits.Add(MakeShared<FJsonValueObject>(FailObj));
		}
	}

	TSharedPtr<FJsonObject> StatsObj = MakeShared<FJsonObject>();
	StatsObj->SetNumberField(TEXT("units_with_bone_cs"), Stats.UnitsWithBoneCS);
	StatsObj->SetNumberField(TEXT("units_with_renderdata"), Stats.UnitsWithRenderData);
	StatsObj->SetNumberField(TEXT("units_missing_renderdata"), Stats.UnitsMissingRenderData);
	StatsObj->SetNumberField(TEXT("simulated_bone_sections"), Stats.SimulatedBoneSections);
	StatsObj->SetNumberField(TEXT("simulated_vert_sections"), Stats.SimulatedVertSections);
	StatsObj->SetNumberField(TEXT("skipped_non_vat_sections"), Stats.SkippedNonVatSections);
	StatsObj->SetNumberField(TEXT("skipped_no_tex_sections"), Stats.SkippedNoTexSections);

	TSharedPtr<FJsonObject> Result = MakeResult(true);
	Result->SetStringField(TEXT("inspection_type"), TEXT("all_units_vat_skinning_audit"));
	Result->SetNumberField(TEXT("scanned"), Scanned);
	Result->SetNumberField(TEXT("failed_count"), FailedUnits.Num());
	Result->SetObjectField(TEXT("stats"), StatsObj);
	Result->SetArrayField(TEXT("failed_units"), FailedUnits);

	const FString JsonOut = ToJsonString(Result);
	if (!OutputPath.IsEmpty())
	{
		FFileHelper::SaveStringToFile(JsonOut, *OutputPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	}
	return JsonOut;
}
} // namespace MassBattleActorUnitEditorMCP

FString UMassBattleUnitEditorMCPApi::MCP_EditorInspectVatAnimation(const FString& SpecJson)
{
	TSharedPtr<FJsonObject> Spec = MassBattleActorUnitEditorMCP::ParseObject(SpecJson);
	if (!Spec.IsValid())
	{
		return MassBattleActorUnitEditorMCP::MakeError(TEXT("SpecJson is not valid JSON."));
	}

	bool bAuditAllUnits = false;
	Spec->TryGetBoolField(TEXT("audit_all_units"), bAuditAllUnits);
	if (bAuditAllUnits)
	{
		return MassBattleActorUnitEditorMCP::RunAllUnitsVatSkinningAudit(Spec);
	}

	FString VatDataPath = MassBattleActorUnitEditorMCP::GetStringField(Spec, TEXT("vat_data_asset"));
	if (VatDataPath.IsEmpty())
	{
		VatDataPath = MassBattleActorUnitEditorMCP::GetStringField(Spec, TEXT("anim_to_texture_data_asset"));
	}
	UMassBattleATTDataAsset* VatData = MassBattleActorUnitEditorMCP::LoadAsset<UMassBattleATTDataAsset>(VatDataPath);
	if (!VatData)
	{
		return MassBattleActorUnitEditorMCP::MakeError(FString::Printf(
			TEXT("vat_data_asset is not a loadable AnimToTextureDataAsset: %s"), *VatDataPath));
	}

	FString SkeletalMeshPath = MassBattleActorUnitEditorMCP::GetStringField(Spec, TEXT("skeletal_mesh"));
	USkeletalMesh* SkeletalMesh = SkeletalMeshPath.IsEmpty()
		? VatData->SkeletalMesh.LoadSynchronous()
		: MassBattleActorUnitEditorMCP::LoadAsset<USkeletalMesh>(SkeletalMeshPath);
	FString StaticMeshPath = MassBattleActorUnitEditorMCP::GetStringField(Spec, TEXT("static_mesh"));
	UStaticMesh* StaticMesh = StaticMeshPath.IsEmpty()
		? VatData->StaticMesh.LoadSynchronous()
		: MassBattleActorUnitEditorMCP::LoadAsset<UStaticMesh>(StaticMeshPath);

	TSharedPtr<FJsonObject> SkinWeights = MassBattleActorUnitEditorMCP::BuildSkinWeightAudit(SkeletalMesh);
	TSharedPtr<FJsonObject> VertexMotion = MassBattleActorUnitEditorMCP::BuildVertexMotionAudit(VatData);
	TSharedPtr<FJsonObject> VatUv = MassBattleActorUnitEditorMCP::BuildVatUvAudit(StaticMesh, VatData->StaticLODIndex, VatData->UVChannel);
	TSharedPtr<FJsonObject> VatMaterials = MassBattleActorUnitEditorMCP::BuildVatMaterialAudit(StaticMesh, SkeletalMesh, VatData);
	TSharedPtr<FJsonObject> CoordinateOrigin = MassBattleActorUnitEditorMCP::BuildCoordinateOriginAudit(SkeletalMesh, StaticMesh);
	double GroundTolerance = 3.0;
	Spec->TryGetNumberField(TEXT("ground_tolerance_uu"), GroundTolerance);
	GroundTolerance = FMath::Clamp(GroundTolerance, 0.0, 100.0);
	TSharedPtr<FJsonObject> AnimationGrounding = MassBattleActorUnitEditorMCP::BuildAnimationGroundingAudit(VatData, SkeletalMesh, GroundTolerance);

	TSet<FString> CanonicalPaths;
	TSharedPtr<FJsonObject> CanonicalAnimations = MassBattleActorUnitEditorMCP::MakeCanonicalSoldierAnimations();
	for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : CanonicalAnimations->Values)
	{
		for (const TSharedPtr<FJsonValue>& Value : Pair.Value->AsArray())
		{
			CanonicalPaths.Add(MassBattleActorUnitEditorMCP::NormalizeObjectPath(Value->AsString()));
		}
	}
	TSet<FString> BakedPaths;
	TArray<TSharedPtr<FJsonValue>> BakedAnimations;
	for (int32 Index = 0; Index < VatData->AnimSequences.Num(); ++Index)
	{
		const FMassBattleATTAnimSequenceInfo& Info = VatData->AnimSequences[Index];
		if (!Info.bEnabled || !Info.AnimSequence)
		{
			continue;
		}
		const FString Path = Info.AnimSequence->GetPathName();
		BakedPaths.Add(MassBattleActorUnitEditorMCP::NormalizeObjectPath(Path));
		TSharedPtr<FJsonObject> Animation = MakeShared<FJsonObject>();
		Animation->SetNumberField(TEXT("index"), Index);
		Animation->SetStringField(TEXT("path"), Path);
		BakedAnimations.Add(MakeShared<FJsonValueObject>(Animation));
	}
	bool bCanonicalProfile = BakedPaths.Num() == CanonicalPaths.Num();
	if (bCanonicalProfile)
	{
		for (const FString& CanonicalPath : CanonicalPaths)
		{
			if (!BakedPaths.Contains(CanonicalPath))
			{
				bCanonicalProfile = false;
				break;
			}
		}
	}

	bool bSkinValid = false;
	bool bHasDeformingWeights = false;
	SkinWeights->TryGetBoolField(TEXT("valid"), bSkinValid);
	SkinWeights->TryGetBoolField(TEXT("has_deforming_skin_weights"), bHasDeformingWeights);
	bool bMotionValid = false;
	bool bHasMotion = false;
	VertexMotion->TryGetBoolField(TEXT("valid"), bMotionValid);
	VertexMotion->TryGetBoolField(TEXT("has_motion"), bHasMotion);
	bool bUvValid = false;
	VatUv->TryGetBoolField(TEXT("valid"), bUvValid);
	bool bMaterialsValid = false;
	VatMaterials->TryGetBoolField(TEXT("valid"), bMaterialsValid);
	bool bCoordinateOriginValid = false;
	bool bOriginPreserved = false;
	CoordinateOrigin->TryGetBoolField(TEXT("valid"), bCoordinateOriginValid);
	CoordinateOrigin->TryGetBoolField(TEXT("origin_preserved"), bOriginPreserved);
	bool bGroundingAuditValid = false;
	AnimationGrounding->TryGetBoolField(TEXT("valid"), bGroundingAuditValid);
	double GroundingIssueCountValue = 0.0;
	AnimationGrounding->TryGetNumberField(TEXT("likely_grounding_issue_count"), GroundingIssueCountValue);
	const int32 GroundingIssueCount = FMath::RoundToInt(GroundingIssueCountValue);

	TArray<TSharedPtr<FJsonValue>> Issues;
	if (!bSkinValid)
	{
		MassBattleActorUnitEditorMCP::AddIssue(Issues, TEXT("error"), TEXT("invalid_skin_weight_data"),
			TEXT("The assembled SkeletalMesh has invalid or unreadable LOD0 skin-weight data."), TEXT("skeletal_mesh"));
	}
	else if (!bHasDeformingWeights)
	{
		MassBattleActorUnitEditorMCP::AddIssue(Issues, TEXT("error"), TEXT("no_deforming_skin_weights"),
			TEXT("The assembled SkeletalMesh has no non-root deforming skin weights; baked skeletal animation would remain rigid."), TEXT("skeletal_mesh"));
	}
	if (!bMotionValid || !bHasMotion)
	{
		MassBattleActorUnitEditorMCP::AddIssue(Issues, TEXT("error"), TEXT("vat_position_frames_are_static"),
			TEXT("The VAT position texture does not contain readable frame-to-frame animation motion."), TEXT("vat_data_asset"));
	}
	if (!bUvValid)
	{
		MassBattleActorUnitEditorMCP::AddIssue(Issues, TEXT("error"), TEXT("invalid_vat_uv_channel"),
			TEXT("The generated StaticMesh does not contain a usable configured VAT lookup UV channel."), TEXT("static_mesh"));
	}
	if (!bMaterialsValid)
	{
		MassBattleActorUnitEditorMCP::AddIssue(Issues, TEXT("error"), TEXT("invalid_vat_material_parameters"),
			TEXT("One or more generated material instances do not have the required VAT mode, UV, influence, texture, or frame parameters."), TEXT("static_mesh"));
	}
	if (!bCoordinateOriginValid || !bOriginPreserved)
	{
		MassBattleActorUnitEditorMCP::AddIssue(Issues, TEXT("error"), TEXT("coordinate_origin_not_preserved"),
			TEXT("The assembled SkeletalMesh and generated VAT StaticMesh do not retain identical LOD0 model-space bounds; conversion may have translated or recentered the unit."), TEXT("static_mesh"));
	}
	if (!bGroundingAuditValid)
	{
		MassBattleActorUnitEditorMCP::AddIssue(Issues, TEXT("error"), TEXT("animation_grounding_audit_failed"),
			TEXT("Source animations could not be evaluated with their authored root-lock settings used by VAT baking."), TEXT("vat_data_asset"));
	}
	else if (GroundingIssueCount > 0)
	{
		MassBattleActorUnitEditorMCP::AddIssue(Issues, TEXT("warning"), TEXT("animation_grounding_issue"),
			FString::Printf(TEXT("%d standing/crouching idle, shooting, or reload animation(s) contain frames where both feet rise above the configured ground tolerance."), GroundingIssueCount),
			TEXT("vat_data_asset"));
	}
	if (!bCanonicalProfile)
	{
		MassBattleActorUnitEditorMCP::AddIssue(Issues, TEXT("warning"), TEXT("noncanonical_soldier_animation_profile"),
			TEXT("The VAT data asset does not contain exactly the 10 canonical /Game/Unit/Action/Solider animations."), TEXT("vat_data_asset"));
	}

	const FString UnitAssetPath = MassBattleActorUnitEditorMCP::GetStringField(Spec, TEXT("unit_asset"));
	if (!UnitAssetPath.IsEmpty())
	{
		UMassBattleAgentConfigDataAsset* UnitAsset = MassBattleActorUnitEditorMCP::LoadAsset<UMassBattleAgentConfigDataAsset>(UnitAssetPath);
		if (!UnitAsset)
		{
			MassBattleActorUnitEditorMCP::AddIssue(Issues, TEXT("error"), TEXT("invalid_unit_asset"),
				FString::Printf(TEXT("unit_asset could not be loaded: %s"), *UnitAssetPath), TEXT("unit_asset"));
		}
		else
		{
			if (UClass* RendererClass = UnitAsset->Visualize.RendererClass.LoadSynchronous())
			{
				if (const AMassBattleAgentRenderer* RendererCdo = RendererClass->GetDefaultObject<AMassBattleAgentRenderer>())
				{
					if (const UStaticMesh* AgentMesh = RendererCdo->AgentMesh.Get())
					{
						bool bUsesCsMaster = false;
						for (const FStaticMaterial& Slot : AgentMesh->GetStaticMaterials())
						{
							if (const UMaterialInterface* BaseMat = Slot.MaterialInterface ? Slot.MaterialInterface->GetBaseMaterial() : nullptr)
							{
								if (BaseMat->GetPathName().Contains(TEXT("M_VATMaster_CS")))
								{
									bUsesCsMaster = true;
									break;
								}
							}
						}
						if (bUsesCsMaster && (!RendererCdo->BoneAnimDataAsset || RendererCdo->BoneRendererMaterials.IsEmpty()))
						{
							MassBattleActorUnitEditorMCP::AddIssue(Issues, TEXT("error"), TEXT("cs_mat_without_bone_att"),
								TEXT("Runtime RendererClass uses M_VATMaster_CS but BoneAnimDataAsset or BoneRendererMaterials is empty."),
								TEXT("unit_asset"));
						}
					}
				}
			}

			const FAnimsData& AnimsData = UnitAsset->AnimShared.AnimData;
			const TPair<const TCHAR*, const FAnimData*> Buckets[] = {
				{ TEXT("IdleAnimData"), &AnimsData.IdleAnimData },
				{ TEXT("MoveAnimData"), &AnimsData.MoveAnimData },
				{ TEXT("FallAnimData"), &AnimsData.FallAnimData },
				{ TEXT("AppearAnimData"), &AnimsData.AppearAnimData },
				{ TEXT("AttackAnimData"), &AnimsData.AttackAnimData },
				{ TEXT("HitAnimData"), &AnimsData.HitAnimData },
				{ TEXT("DeathAnimData"), &AnimsData.DeathAnimData },
				{ TEXT("OtherAnimData"), &AnimsData.OtherAnimData }
			};
			for (const auto& BucketPair : Buckets)
			{
				for (int32 Slot = 0; Slot < AnimationHelpers::SlotsPerBucket; ++Slot)
				{
					const FVector4f Vec = AnimationHelpers::GetDataFromIndex(*BucketPair.Value, Slot);
					if (Vec.X < 0.0f || (Vec.X == 0.0f && Vec.Y == 0.0f && Vec.Z == 0.0f && Vec.W == 0.0f))
					{
						continue;
					}
					if (Vec.W < Vec.Z)
					{
						MassBattleActorUnitEditorMCP::AddIssue(Issues, TEXT("error"), TEXT("anim_end_lt_start"),
							FString::Printf(TEXT("%s.Anim%d has EndFrame (%g) < StartFrame (%g)."), BucketPair.Key, Slot, Vec.W, Vec.Z),
							TEXT("unit_asset"));
					}
					if (Vec.Z < 0.0f || Vec.W >= VatData->NumFrames || Vec.Z >= VatData->NumFrames)
					{
						MassBattleActorUnitEditorMCP::AddIssue(Issues, TEXT("error"), TEXT("anim_exceeds_att_frames"),
							FString::Printf(TEXT("%s.Anim%d frame range [%g, %g] exceeds ATT NumFrames (%d)."), BucketPair.Key, Slot, Vec.Z, Vec.W, VatData->NumFrames),
							TEXT("unit_asset"));
					}
					const int32 AnimIdx = FMath::RoundToInt(Vec.X);
					if (!VatData->Animations.IsValidIndex(AnimIdx))
					{
						MassBattleActorUnitEditorMCP::AddIssue(Issues, TEXT("error"), TEXT("anim_index_oob"),
							FString::Printf(TEXT("%s.Anim%d animation index %d is out of ATT bounds."), BucketPair.Key, Slot, AnimIdx),
							TEXT("unit_asset"));
					}
					else if (FMath::RoundToInt(Vec.Z) != VatData->Animations[AnimIdx].StartFrame
						|| FMath::RoundToInt(Vec.W) != VatData->Animations[AnimIdx].EndFrame)
					{
						MassBattleActorUnitEditorMCP::AddIssue(Issues, TEXT("error"), TEXT("anim_mismatch_att_slot"),
							FString::Printf(TEXT("%s.Anim%d frames [%g, %g] do not match ATT slot %d [%d, %d]."),
								BucketPair.Key, Slot, Vec.Z, Vec.W, AnimIdx, VatData->Animations[AnimIdx].StartFrame, VatData->Animations[AnimIdx].EndFrame),
							TEXT("unit_asset"));
					}
				}
			}
		}
	}

	const bool bHealthy = !MassBattleActorUnitEditorMCP::HasErrors(Issues);
	TSharedPtr<FJsonObject> Result = MassBattleActorUnitEditorMCP::MakeResult(true);
	Result->SetStringField(TEXT("inspection_type"), TEXT("vat_animation_readiness"));
	Result->SetBoolField(TEXT("healthy"), bHealthy);
	Result->SetStringField(TEXT("vat_data_asset"), VatData->GetPathName());
	Result->SetStringField(TEXT("mode"), VatData->Mode == EMassBattleATTMode::Vertex ? TEXT("VertexMode") : TEXT("BoneMode"));
	Result->SetStringField(TEXT("skeletal_mesh"), SkeletalMesh ? SkeletalMesh->GetPathName() : FString());
	Result->SetStringField(TEXT("static_mesh"), StaticMesh ? StaticMesh->GetPathName() : FString());
	Result->SetNumberField(TEXT("sample_rate"), VatData->SampleRate);
	Result->SetNumberField(TEXT("animation_count"), BakedPaths.Num());
	Result->SetNumberField(TEXT("frame_count"), VatData->NumFrames);
	Result->SetBoolField(TEXT("uses_canonical_soldier_profile"), bCanonicalProfile);
	Result->SetArrayField(TEXT("baked_animations"), BakedAnimations);
	Result->SetObjectField(TEXT("skin_weights"), SkinWeights);
	Result->SetObjectField(TEXT("vat_motion"), VertexMotion);
	Result->SetObjectField(TEXT("vertex_motion"), VertexMotion);
	Result->SetObjectField(TEXT("vat_uv"), VatUv);
	Result->SetObjectField(TEXT("vat_materials"), VatMaterials);
	Result->SetObjectField(TEXT("coordinate_origin"), CoordinateOrigin);
	Result->SetObjectField(TEXT("animation_grounding"), AnimationGrounding);
	Result->SetArrayField(TEXT("issues"), Issues);
	return MassBattleActorUnitEditorMCP::ToJsonString(Result);
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMassBattleVatDeclaredSwitchAuditTest, "MassBattle.MCP.VatDeclaredSwitchAudit",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMassBattleVatDeclaredSwitchAuditTest::RunTest(const FString& Parameters)
{
	for (bool bBoneMode : { true, false })
	{
		const TCHAR* ParentPath = bBoneMode
			? TEXT("/MassBattle/Core/AgentRenderer/VAT/M_VATMaster_CS.M_VATMaster_CS")
			: TEXT("/MassBattle/Core/AgentRenderer/VAT/M_VATMaster.M_VATMaster");
		UMaterialInterface* Parent = LoadObject<UMaterialInterface>(nullptr, ParentPath);
		if (!TestNotNull(TEXT("VAT master material is available"), Parent)) return false;
		UMaterialInstanceConstant* Instance = NewObject<UMaterialInstanceConstant>();
		Instance->SetParentEditorOnly(Parent);
		for (EMaterialParameterAssociation Association : { EMaterialParameterAssociation::GlobalParameter, EMaterialParameterAssociation::LayerParameter })
		{
			UMaterialEditingLibrary::SetMaterialInstanceStaticSwitchParameterValue(Instance, TEXT("BoneMode"), bBoneMode, Association);
			UMaterialEditingLibrary::SetMaterialInstanceStaticSwitchParameterValue(Instance, TEXT("UseVAT"), true, Association);
			UMaterialEditingLibrary::SetMaterialInstanceStaticSwitchParameterValue(Instance, TEXT("LegacyAnimData"), false, Association);
			UMaterialEditingLibrary::SetMaterialInstanceStaticSwitchParameterValue(Instance, TEXT("UseUV0"), false, Association);
			UMaterialEditingLibrary::SetMaterialInstanceStaticSwitchParameterValue(Instance, TEXT("UseUV1"), true, Association);
			UMaterialEditingLibrary::SetMaterialInstanceStaticSwitchParameterValue(Instance, TEXT("UseUV2"), false, Association);
			UMaterialEditingLibrary::SetMaterialInstanceStaticSwitchParameterValue(Instance, TEXT("UseUV3"), false, Association);
			UMaterialEditingLibrary::SetMaterialInstanceStaticSwitchParameterValue(Instance, TEXT("UseFourInfluences"), true, Association);
			UMaterialEditingLibrary::SetMaterialInstanceStaticSwitchParameterValue(Instance, TEXT("UseTwoInfluences"), false, Association);
		}
		UStaticMesh* Mesh = NewObject<UStaticMesh>();
		Mesh->GetStaticMaterials().Add(FStaticMaterial(Instance));
		UMassBattleATTDataAsset* Data = NewObject<UMassBattleATTDataAsset>();
		Data->Mode = bBoneMode ? EMassBattleATTMode::Bone : EMassBattleATTMode::Vertex;
		Data->UVChannel = 1;
		Data->NumBoneInfluences = EMassBattleATTNumBoneInfluences::Four;
		const TSharedPtr<FJsonObject> Audit = MassBattleActorUnitEditorMCP::BuildVatMaterialAudit(Mesh, nullptr, Data);
		const TSharedPtr<FJsonObject> Material = Audit->GetArrayField(TEXT("materials"))[0]->AsObject();
		TestTrue(bBoneMode ? TEXT("CS master does not require a retired legacy switch")
			: TEXT("Vertex decoding ignores unused bone influence switches"), Material->GetBoolField(TEXT("critical_static_switches_valid")));
	}
	return !HasAnyErrors();
}
#endif

FString UMassBattleUnitEditorMCPApi::MCP_EditorPlanCreateVatUnitFromActor(const FString& SpecJson)
{
	TSharedPtr<FJsonObject> Spec = MassBattleActorUnitEditorMCP::ParseObject(SpecJson);
	if (!Spec.IsValid())
	{
		return MassBattleActorUnitEditorMCP::MakeError(TEXT("SpecJson is not valid JSON."));
	}

	MassBattleActorUnitEditorMCP::FActorAssemblyContext Context;
	TSharedPtr<FJsonObject> Inspection = MassBattleActorUnitEditorMCP::BuildInspectionResult(Spec, Context);
	TArray<TSharedPtr<FJsonValue>> Issues = Context.Issues;
	TSharedPtr<FJsonObject> ResolvedActorSpec = MakeShared<FJsonObject>();
	ResolvedActorSpec->Values = Spec->Values;
	TSharedPtr<FJsonObject> AnimationResolution = MassBattleActorUnitEditorMCP::ResolveActorDefaultAnimations(ResolvedActorSpec, Context, Issues);
	TSharedPtr<FJsonObject> SampleRateResolution = MassBattleActorUnitEditorMCP::ResolveActorVatSampleRate(ResolvedActorSpec, Issues);
	TSharedPtr<FJsonObject> LodResolution = MassBattleActorUnitEditorMCP::ResolveActorVatLodDefaults(ResolvedActorSpec, Issues);
	MassBattleActorUnitEditorMCP::AddRequiredVatSpecIssues(ResolvedActorSpec, Issues);

	FString PackageName;
	FString AssetName;
	FString ObjectPath;
	FString PathError;
	if (!MassBattleActorUnitEditorMCP::ResolveAssemblyOutput(ResolvedActorSpec, PackageName, AssetName, ObjectPath, PathError))
	{
		MassBattleActorUnitEditorMCP::AddIssue(Issues, TEXT("error"), TEXT("invalid_assembly_output"), PathError, TEXT("assembled_skeletal_mesh_path"));
	}

	bool bOverwriteExisting = false;
	ResolvedActorSpec->TryGetBoolField(TEXT("overwrite_existing"), bOverwriteExisting);
	const bool bAssemblyExists = MassBattleActorUnitEditorMCP::AssetExistsWithoutLoading(ObjectPath);
	if (bAssemblyExists && !bOverwriteExisting)
	{
		MassBattleActorUnitEditorMCP::AddIssue(Issues, TEXT("error"), TEXT("assembled_skeletal_mesh_exists"),
			FString::Printf(TEXT("Assembled SkeletalMesh exists and overwrite_existing is false: %s"), *ObjectPath),
			TEXT("overwrite_existing"));
	}
	else if (bAssemblyExists)
	{
		MassBattleActorUnitEditorMCP::AddIssue(Issues, TEXT("warning"), TEXT("assembled_skeletal_mesh_will_overwrite"),
			FString::Printf(TEXT("Existing assembled SkeletalMesh will be replaced: %s"), *ObjectPath),
			TEXT("overwrite_existing"));
	}

	TSharedPtr<FJsonObject> ResolvedVatSpec = MassBattleActorUnitEditorMCP::MakeResolvedVatSpec(ResolvedActorSpec, ObjectPath);
	const bool bApplicable = !MassBattleActorUnitEditorMCP::HasErrors(Issues);
	TSharedPtr<FJsonObject> Result = MassBattleActorUnitEditorMCP::MakeResult(true);
	Result->SetStringField(TEXT("editor_workflow"), TEXT("Actor component assembly -> strict VAT unit authoring plan"));
	Result->SetBoolField(TEXT("applicable"), bApplicable);
	Result->SetStringField(TEXT("assembled_skeletal_mesh"), ObjectPath);
	Result->SetStringField(TEXT("assembly_status"), bAssemblyExists ? (bOverwriteExisting ? TEXT("would_overwrite") : TEXT("blocked_existing")) : TEXT("would_create"));
	Result->SetObjectField(TEXT("inspection"), Inspection);
	Result->SetObjectField(TEXT("animation_resolution"), AnimationResolution);
	Result->SetObjectField(TEXT("vat_sample_rate_resolution"), SampleRateResolution);
	Result->SetObjectField(TEXT("vat_lod_resolution"), LodResolution);
	Result->SetObjectField(TEXT("resolved_vat_spec"), ResolvedVatSpec);
	Result->SetArrayField(TEXT("issues"), Issues);
	return MassBattleActorUnitEditorMCP::ToJsonString(Result);
}

FString UMassBattleUnitEditorMCPApi::MCP_EditorApplyCreateVatUnitFromActor(const FString& SpecJson, bool bSaveAssets)
{
	TSharedPtr<FJsonObject> Spec = MassBattleActorUnitEditorMCP::ParseObject(SpecJson);
	if (!Spec.IsValid())
	{
		return MassBattleActorUnitEditorMCP::MakeError(TEXT("SpecJson is not valid JSON."));
	}

	const FString PlanResultString = MCP_EditorPlanCreateVatUnitFromActor(SpecJson);
	TSharedPtr<FJsonObject> Plan = MassBattleActorUnitEditorMCP::ParseObject(PlanResultString);
	bool bApplicable = false;
	if (!Plan.IsValid() || !Plan->TryGetBoolField(TEXT("applicable"), bApplicable) || !bApplicable)
	{
		TSharedPtr<FJsonObject> Result = MassBattleActorUnitEditorMCP::MakeResult(false);
		Result->SetStringField(TEXT("error"), TEXT("Actor VAT unit plan is not applicable; no assets were written."));
		if (Plan.IsValid())
		{
			Result->SetObjectField(TEXT("plan"), Plan);
		}
		else
		{
			Result->SetStringField(TEXT("plan_raw"), PlanResultString);
		}
		return MassBattleActorUnitEditorMCP::ToJsonString(Result);
	}

	bool bDryRun = false;
	Spec->TryGetBoolField(TEXT("dry_run"), bDryRun);
	Spec->TryGetBoolField(TEXT("preview_only"), bDryRun);
	if (bDryRun)
	{
		return PlanResultString;
	}

	TSharedPtr<FJsonObject> AssemblyResult = MassBattleActorUnitEditorMCP::CreateAssembledSkeletalMesh(Spec, bSaveAssets);
	if (!AssemblyResult.IsValid() || !AssemblyResult->GetBoolField(TEXT("success")))
	{
		TSharedPtr<FJsonObject> Result = MassBattleActorUnitEditorMCP::MakeResult(false);
		Result->SetStringField(TEXT("error"), TEXT("Actor assembly failed; the VAT workflow was not started."));
		Result->SetObjectField(TEXT("plan"), Plan);
		if (AssemblyResult.IsValid())
		{
			Result->SetObjectField(TEXT("assembly"), AssemblyResult);
		}
		return MassBattleActorUnitEditorMCP::ToJsonString(Result);
	}

	FString AssembledMeshPath;
	AssemblyResult->TryGetStringField(TEXT("assembled_skeletal_mesh"), AssembledMeshPath);
	TSharedPtr<FJsonObject> ResolvedVatSpec = MakeShared<FJsonObject>();
	const TSharedPtr<FJsonObject>* PlannedVatSpec = nullptr;
	if (Plan->TryGetObjectField(TEXT("resolved_vat_spec"), PlannedVatSpec) && PlannedVatSpec && PlannedVatSpec->IsValid())
	{
		ResolvedVatSpec->Values = (*PlannedVatSpec)->Values;
		ResolvedVatSpec->SetStringField(TEXT("skeletal_mesh"), AssembledMeshPath);
	}
	else
	{
		ResolvedVatSpec = MassBattleActorUnitEditorMCP::MakeResolvedVatSpec(Spec, AssembledMeshPath);
	}
	const FString VatResultString = MCP_EditorApplyCreateVatUnit(MassBattleActorUnitEditorMCP::ToJsonString(ResolvedVatSpec), bSaveAssets);
	TSharedPtr<FJsonObject> VatResult = MassBattleActorUnitEditorMCP::ParseObject(VatResultString);
	const bool bVatSuccess = VatResult.IsValid() && VatResult->GetBoolField(TEXT("success"));

	TSharedPtr<FJsonObject> Result = MassBattleActorUnitEditorMCP::MakeResult(bVatSuccess);
	Result->SetStringField(TEXT("editor_workflow"), TEXT("Actor component assembly -> strict VAT unit authoring apply"));
	Result->SetBoolField(TEXT("save_assets"), bSaveAssets);
	Result->SetObjectField(TEXT("plan"), Plan);
	Result->SetObjectField(TEXT("assembly"), AssemblyResult);
	Result->SetObjectField(TEXT("resolved_vat_spec"), ResolvedVatSpec);
	if (VatResult.IsValid())
	{
		Result->SetObjectField(TEXT("vat_result"), VatResult);
	}
	else
	{
		Result->SetStringField(TEXT("vat_result_raw"), VatResultString);
	}
	if (!bVatSuccess)
	{
		Result->SetStringField(TEXT("error"), TEXT("The assembled SkeletalMesh was created, but strict VAT unit authoring failed."));
	}
	return MassBattleActorUnitEditorMCP::ToJsonString(Result);
}
